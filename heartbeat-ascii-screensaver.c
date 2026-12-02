// heartbeat-ascii-screensaver (antes latido) — salvapantallas ASCII: un corazón que late en un monitor y ondas que cruzan todos.
// Wayland layer-shell + OpenGL ES 3. Dos pasadas: la escena se calcula una vez por celda de
// carácter (unas decenas de miles por pantalla) y luego cada píxel solo copia su glifo.
// Sale con cualquier tecla o clic.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <dirent.h>
#include <signal.h>
#include <strings.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <fontconfig/fontconfig.h>
#include <png.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <wayland-client.h>
#include <wayland-egl.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "ext-session-lock-v1-client-protocol.h"

#define NAME "heartbeat-ascii-screensaver"
#include <xkbcommon/xkbcommon.h>
#include <pthread.h>
#include <pwd.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define LEVELS 64

// ---------------------------------------------------------------- opciones
static const char *opt_heart = "DP-2";
static bool opt_vessels = true;
static bool opt_clock = false;
static float opt_clock_size = 20; // % de la altura del monitor
static char opt_clock_corner[16] = "top-left";
static int opt_clock_format = 24;
static const char *opt_clock_font = "sans-serif:width=75:weight=black";
static double opt_fps = 60, opt_bpm = 66, opt_speed = 650, opt_timeout = 0;
static int opt_font_px = 10;
static const char *opt_font = "monospace:style=Bold";
static const char *opt_image = NULL;
static double opt_tilt = 20; // grados; positivo = inclinado hacia la derecha
static bool opt_lock = false; // pedir la contraseña del usuario para quitarlo (bloqueo de sesión real)

// ---------------------------------------------------------------- bloqueo con contraseña
static struct ext_session_lock_manager_v1 *lock_mgr;
static struct ext_session_lock_v1 *session_lock;
static bool unlock_ok;
static struct xkb_context *xkb_ctx;
static struct xkb_keymap *xkb_km;
static struct xkb_state *xkb_st;
static char pw[256]; static int pwlen, pw_chars;
static double open_val, open_target, open_start = -1, last_key, wrong_at = -1e9, closed_at = -1e9, melt_dur = 0;
// comprobación en un hilo aparte con unix_chkpwd (el ayudante de PAM): ~15 ms, no bloquea la animación
static pthread_mutex_t chk_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t chk_cv = PTHREAD_COND_INITIALIZER;
static char chk_buf[256];
static unsigned chk_gen, chk_done, enter_gen;
static volatile unsigned fail_gen;
static volatile int chk_ok;
static int chk_efd = -1;
static char user_name[64];
static const char *test_type;
static double test_delay = 1.2, test_esc = -1;

// ---------------------------------------------------------------- estado
struct output {
	struct wl_list link;
	uint32_t gname;
	struct wl_output *wl;
	struct zxdg_output_v1 *xdg;
	char name[64];
	int x, y, w, h; // lógico, global
	struct wl_surface *surf;
	struct zwlr_layer_surface_v1 *layer;
	struct ext_session_lock_surface_v1 *lsurf;
	struct wl_egl_window *ewin;
	EGLSurface es;
	int sw, sh;     // tamaño configurado
	bool configured, frame_pending;
	GLuint fbo, tex; int gw, gh;
};

static struct wl_display *dpy;
static struct wl_compositor *compositor;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct zxdg_output_manager_v1 *xdg_mgr;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_keyboard *keyboard;
static struct wl_list outputs;
static bool running = true, started = false;
static double t0, now_t;

static EGLDisplay edpy;
static EGLContext ectx;
static EGLConfig ecfg;
static GLuint prog_scene, prog_glyph, atlas_tex, img_tex, clock_tex;
static bool has_img;
static int cell_w, cell_h;

static double mono(void) {
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static bool input_armed(void) { return mono() - t0 > 0.35; }
static void quit(void) { if (input_armed()) running = false; }

static bool check_pw(const char *p) {
	int fd[2];
	if (pipe2(fd, O_CLOEXEC)) return false;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fd[0], 0);
		execl("/usr/bin/unix_chkpwd", "unix_chkpwd", user_name, "nullok", (char *)NULL);
		_exit(127);
	}
	close(fd[0]);
	if (pid < 0) { close(fd[1]); return false; }
	ssize_t w = write(fd[1], p, strlen(p) + 1); (void)w; // contraseña + '\0', como pam_unix
	close(fd[1]);
	int st = 0;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}
static void *checker(void *arg) {
	char b[256];
	for (;;) {
		pthread_mutex_lock(&chk_mx);
		while (chk_done == chk_gen) pthread_cond_wait(&chk_cv, &chk_mx);
		unsigned g = chk_gen;
		memcpy(b, chk_buf, sizeof b);
		pthread_mutex_unlock(&chk_mx);
		bool ok = b[0] && check_pw(b);
		explicit_bzero(b, sizeof b);
		pthread_mutex_lock(&chk_mx);
		chk_done = g;
		if (ok) chk_ok = 1; else if (g == enter_gen) fail_gen = g;
		pthread_mutex_unlock(&chk_mx);
		uint64_t one = 1; ssize_t w = write(chk_efd, &one, sizeof one); (void)w;
	}
	return NULL;
}
static void submit(bool enter) {
	pthread_mutex_lock(&chk_mx);
	memcpy(chk_buf, pw, sizeof pw);
	chk_gen++;
	if (enter) enter_gen = chk_gen;
	pthread_cond_signal(&chk_cv);
	pthread_mutex_unlock(&chk_mx);
}
static void pw_clear(void) {
	explicit_bzero(pw, sizeof pw); pwlen = pw_chars = 0;
	pthread_mutex_lock(&chk_mx); explicit_bzero(chk_buf, sizeof chk_buf); pthread_mutex_unlock(&chk_mx);
}
static void lock_key(uint32_t key) {
	if (!xkb_st || !input_armed()) return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xkb_st, key + 8);
	last_key = mono();
	if (sym == XKB_KEY_Escape) { pw_clear(); open_target = 0; return; }
	if (sym == XKB_KEY_BackSpace) {
		if (pwlen) {
			do pwlen--; while (pwlen > 0 && (pw[pwlen] & 0xC0) == 0x80);
			explicit_bzero(pw + pwlen, sizeof pw - pwlen);
			pw_chars--;
			submit(false);
		}
		return;
	}
	bool opener = sym == XKB_KEY_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter;
	if (opener && !pwlen) { // con el campo vacío, Espacio/Enter solo abren el corazón (no se escriben)
		if (open_target < 1) { open_target = 1; if (open_start < 0) open_start = mono() - t0; }
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { submit(true); return; }
	char u[16];
	int n = xkb_state_key_get_utf8(xkb_st, key + 8, u, sizeof u);
	if (n <= 0 || (unsigned char)u[0] < 0x20 || u[0] == 0x7f || pwlen + n >= (int)sizeof pw - 1) return;
	memcpy(pw + pwlen, u, n); pwlen += n; pw_chars++;
	explicit_bzero(u, sizeof u);
	if (open_target < 1) { open_target = 1; if (open_start < 0) open_start = mono() - t0; }
	submit(false); // sin Enter: se prueba con cada tecla y entra en cuanto es correcta
}

// ---------------------------------------------------------------- shaders
static const char *VS =
	"#version 300 es\n"
	"void main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";

#include "scene.h" // shaders/scene.glsl (+ vasos), generado por tools/embed.py

static const char *FS_GLYPH =
"#version 300 es\n"
"precision highp float; precision highp int;\n"
"uniform sampler2D uScene, uAtlas;\n"
"uniform vec2 uCell, uShift; uniform float uResY, uFade;\n"
"out vec4 o;\n"
"void main(){\n"
"  vec2 p=vec2(gl_FragCoord.x,uResY-gl_FragCoord.y)+uShift;\n"
"  vec2 c=floor(p/uCell);\n"
"  vec4 s=texelFetch(uScene,ivec2(c),0);\n"
"  int g=int(s.a*" "63.0" "+.5);\n"
"  ivec2 l=ivec2(p-c*uCell);\n"
"  float ink=texelFetch(uAtlas,ivec2(g*int(uCell.x)+l.x,l.y),0).r;\n"
"  o=vec4(s.rgb*ink*uFade,1.);\n"
"}\n";

static GLuint compile(GLenum type, const char *src) {
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { char log[4096]; glGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "shader: %s\n", log); exit(1); }
	return s;
}
static GLuint link_prog(const char *fs) {
	GLuint p = glCreateProgram();
	glAttachShader(p, compile(GL_VERTEX_SHADER, VS));
	glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
	glLinkProgram(p);
	GLint ok; glGetProgramiv(p, GL_LINK_STATUS, &ok);
	if (!ok) { char log[4096]; glGetProgramInfoLog(p, sizeof log, NULL, log); fprintf(stderr, "link: %s\n", log); exit(1); }
	return p;
}

// ---------------------------------------------------------------- atlas de glifos
// Renderiza el ASCII imprimible, mide la tinta de cada carácter y monta 64 niveles de densidad
// (el 0 es el espacio). Así la rampa es exacta para la fuente que haya.
static char *font_path(void) {
	if (strchr(opt_font, '/')) return strdup(opt_font);
	FcInit();
	FcPattern *pat = FcNameParse((const FcChar8 *)opt_font);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	FcResult r; FcPattern *m = FcFontMatch(NULL, pat, &r);
	char *out = NULL; FcChar8 *file;
	if (m && FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch) out = strdup((char *)file);
	if (m) FcPatternDestroy(m);
	FcPatternDestroy(pat);
	return out;
}

static void build_atlas(void) {
	FT_Library ft; FT_Face face;
	char *path = font_path();
	if (!path || FT_Init_FreeType(&ft) || FT_New_Face(ft, path, 0, &face)) { fprintf(stderr, NAME ": cannot open font %s\n", path ? path : opt_font); exit(1); }
	FT_Set_Pixel_Sizes(face, 0, opt_font_px);
	int asc = face->size->metrics.ascender >> 6, desc = -(face->size->metrics.descender >> 6);
	FT_Load_Char(face, 'M', FT_LOAD_DEFAULT);
	cell_w = (face->glyph->advance.x + 63) >> 6;
	cell_h = asc + desc;
	int n = 127 - 32;
	uint8_t *glyphs = calloc((size_t)n * cell_w * cell_h, 1);
	float cov[95]; float maxc = 0;
	for (int c = 32; c < 127; c++) {
		uint8_t *g = glyphs + (size_t)(c - 32) * cell_w * cell_h;
		if (c > 32 && !FT_Load_Char(face, c, FT_LOAD_RENDER | FT_LOAD_TARGET_LIGHT)) {
			FT_Bitmap *b = &face->glyph->bitmap;
			int ox = face->glyph->bitmap_left, oy = asc - face->glyph->bitmap_top;
			for (unsigned y = 0; y < b->rows; y++)
				for (unsigned x = 0; x < b->width; x++) {
					int px = ox + (int)x, py = oy + (int)y;
					if (px >= 0 && px < cell_w && py >= 0 && py < cell_h) g[py * cell_w + px] = b->buffer[y * b->pitch + x];
				}
		}
		double s = 0;
		for (int i = 0; i < cell_w * cell_h; i++) s += g[i];
		cov[c - 32] = (float)(s / 255.0 / (cell_w * cell_h));
		if (cov[c - 32] > maxc) maxc = cov[c - 32];
	}
	int aw = LEVELS * cell_w;
	uint8_t *atlas = calloc((size_t)aw * cell_h, 1);
	for (int lv = 1; lv < LEVELS; lv++) {
		float target = maxc * lv / (LEVELS - 1);
		int best = 1; float bd = 1e9f;
		for (int i = 1; i < n; i++) {
			if (i == '_' - 32 || i == '`' - 32) continue; // tinta descolocada
			float d = fabsf(cov[i] - target);
			if (d < bd) { bd = d; best = i; }
		}
		uint8_t *g = glyphs + (size_t)best * cell_w * cell_h;
		for (int y = 0; y < cell_h; y++) memcpy(atlas + (size_t)y * aw + lv * cell_w, g + y * cell_w, cell_w);
	}
	glGenTextures(1, &atlas_tex);
	glBindTexture(GL_TEXTURE_2D, atlas_tex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, cell_h, 0, GL_RED, GL_UNSIGNED_BYTE, atlas);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	free(atlas); free(glyphs); free(path);
	FT_Done_Face(face); FT_Done_FreeType(ft);
}

// ---------------------------------------------------------------- imagen del corazón
// Se usa el canal rojo (dibujo rojo sobre negro). Mipmaps: la GPU promedia la imagen por celda.
static void load_image(void) {
	char def[512];
	const char *path = opt_image;
	if (!path) {
		const char *xd = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
		if (xd) snprintf(def, sizeof def, "%s/" NAME "/heart.png", xd);
		else snprintf(def, sizeof def, "%s/.local/share/" NAME "/heart.png", home ? home : "");
		path = def;
	}
	png_image im; memset(&im, 0, sizeof im); im.version = PNG_IMAGE_VERSION;
	if (!png_image_begin_read_from_file(&im, path)) { fprintf(stderr, NAME ": no heart image at %s (waves only)\n", path); return; }
	im.format = PNG_FORMAT_RGB;
	uint8_t *rgb = malloc(PNG_IMAGE_SIZE(im));
	if (!rgb || !png_image_finish_read(&im, NULL, rgb, 0, NULL)) { fprintf(stderr, NAME ": cannot read image %s\n", path); free(rgb); return; }
	size_t n = (size_t)im.width * im.height;
	uint8_t *r = malloc(n);
	for (size_t i = 0; i < n; i++) r[i] = rgb[i * 3];
	glGenTextures(1, &img_tex);
	glBindTexture(GL_TEXTURE_2D, img_tex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, im.width, im.height, 0, GL_RED, GL_UNSIGNED_BYTE, r);
	glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	free(r); free(rgb);
	has_img = true;
}

// ---------------------------------------------------------------- reloj
// Cifras 0-9 y ':' en una tira de casillas CW×CH. Cada cifra se estira para que su tinta mida
// CINK de alto y CINK/2 de ancho (más alta que ancha) y se emborrona: al cortar el campo por la
// mitad en el shader quedan bordes suaves y esquinas redondeadas. Además se buscan los puntos más
// bajos de cada cifra, de donde gotea la sangre.
#define CW 176
#define CH 288
#define CINK 200
#define CBASE (CH - 44)
static float clock_drip[11][3][2]; // por cifra: hasta 3 goteos (x, y en px de casilla), x<0 = nada

static char *match_font(const char *pattern) {
	FcPattern *pat = FcNameParse((const FcChar8 *)pattern);
	FcConfigSubstitute(NULL, pat, FcMatchPattern);
	FcDefaultSubstitute(pat);
	FcResult r; FcPattern *m = FcFontMatch(NULL, pat, &r);
	char *out = NULL; FcChar8 *file;
	if (m && FcPatternGetString(m, FC_FILE, 0, &file) == FcResultMatch) out = strdup((char *)file);
	if (m) FcPatternDestroy(m);
	FcPatternDestroy(pat);
	return out;
}

static void blur(float *a, int w, int h, int r) { // 3 pasadas de caja ≈ gaussiana
	float *tmp = malloc(sizeof(float) * (size_t)(w > h ? w : h));
	for (int pass = 0; pass < 3; pass++) {
		for (int y = 0; y < h; y++) {
			for (int x = 0; x < w; x++) {
				float s = 0; int n = 0;
				for (int k = -r; k <= r; k++) { int xx = x + k; if (xx >= 0 && xx < w) { s += a[y * w + xx]; } n++; }
				tmp[x] = s / n;
			}
			memcpy(a + y * w, tmp, sizeof(float) * w);
		}
		for (int x = 0; x < w; x++) {
			for (int y = 0; y < h; y++) {
				float s = 0; int n = 0;
				for (int k = -r; k <= r; k++) { int yy = y + k; if (yy >= 0 && yy < h) { s += a[yy * w + x]; } n++; }
				tmp[y] = s / n;
			}
			for (int y = 0; y < h; y++) a[y * w + x] = tmp[y];
		}
	}
	free(tmp);
}

static void build_clock(void) {
	char *path = opt_clock_font && *opt_clock_font == '/' ? strdup(opt_clock_font) : match_font(opt_clock_font);
	FT_Library ft; FT_Face face;
	if (!path || FT_Init_FreeType(&ft) || FT_New_Face(ft, path, 0, &face)) { fprintf(stderr, NAME ": cannot open clock font\n"); opt_clock = false; free(path); return; }
	// medir el 0 para escalar: tinta CINK de alto y CINK/2 de ancho
	FT_Set_Pixel_Sizes(face, 0, 200);
	FT_Load_Char(face, '0', FT_LOAD_RENDER);
	float h0 = face->glyph->bitmap.rows, w0 = face->glyph->bitmap.width;
	if (h0 < 1 || w0 < 1) { opt_clock = false; return; }
	FT_Set_Pixel_Sizes(face, 0, (FT_UInt)(200 * CINK / h0));
	float sx = (CINK * 0.5f) / (w0 * CINK / h0);
	FT_Matrix mt = { (FT_Fixed)(sx * 65536), 0, 0, 0x10000 };
	FT_Set_Transform(face, &mt, NULL);
	int W = CW * 11;
	float *f = calloc((size_t)W * CH, sizeof(float));
	const char *chars = "0123456789:";
	for (int i = 0; i < 11; i++) {
		if (FT_Load_Char(face, chars[i], FT_LOAD_RENDER)) continue;
		FT_Bitmap *b = &face->glyph->bitmap;
		int ox = i * CW + (CW - (int)b->width) / 2, oy = CBASE - face->glyph->bitmap_top;
		if (chars[i] == ':') oy = CBASE - CINK / 2 - (int)b->rows / 2; // los dos puntos, centrados en la cifra
		for (unsigned y = 0; y < b->rows; y++)
			for (unsigned x = 0; x < b->width; x++) {
				int px = ox + (int)x, py = oy + (int)y;
				if (px >= i * CW && px < (i + 1) * CW && py >= 0 && py < CH) f[py * W + px] = b->buffer[y * b->pitch + x] / 255.f;
			}
	}
	FT_Done_Face(face); FT_Done_FreeType(ft); free(path);
	blur(f, W, CH, 4);
	// goteos: puntos más bajos (mínimos locales del perfil inferior) de cada cifra
	for (int i = 0; i < 11; i++) {
		int bot[CW];
		for (int x = 0; x < CW; x++) {
			bot[x] = -1;
			for (int y = CH - 1; y >= 0; y--) if (f[y * W + i * CW + x] > .5f) { bot[x] = y; break; }
		}
		float cand[CW][2]; int nc = 0;
		for (int x = 0; x < CW; x++) {
			if (bot[x] < 0) continue;
			bool peak = true;
			for (int k = -16; k <= 16 && peak; k++) { int xx = x + k; if (xx >= 0 && xx < CW && bot[xx] > bot[x]) peak = false; }
			if (!peak) continue;
			int x1 = x; while (x1 + 1 < CW && bot[x1 + 1] == bot[x]) x1++;   // meseta: su centro
			cand[nc][0] = (x + x1) * .5f; cand[nc][1] = bot[x]; nc++;
			x = x1 + 8;
		}
		for (int k = 0; k < 3; k++) clock_drip[i][k][0] = -1;
		int got = 0;
		while (got < 3) { // los más bajos primero, separados
			int best = -1;
			for (int c = 0; c < nc; c++) {
				if (cand[c][0] < 0) continue;
				bool far = true;
				for (int g = 0; g < got; g++) if (fabsf(cand[c][0] - clock_drip[i][g][0]) < 30) far = false;
				if (!far) { cand[c][0] = -1; continue; }
				if (best < 0 || cand[c][1] > cand[best][1]) best = c;
			}
			if (best < 0) break;
			clock_drip[i][got][0] = cand[best][0]; clock_drip[i][got][1] = cand[best][1] + 1;
			cand[best][0] = -1; got++;
		}
	}
	uint8_t *u = malloc((size_t)W * CH);
	for (int i = 0; i < W * CH; i++) u[i] = (uint8_t)(fminf(f[i], 1.f) * 255.f + .5f);
	glGenTextures(1, &clock_tex);
	glBindTexture(GL_TEXTURE_2D, clock_tex);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, W, CH, 0, GL_RED, GL_UNSIGNED_BYTE, u);
	glGenerateMipmap(GL_TEXTURE_2D);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	free(u); free(f);
}

// Uniformes del reloj para el monitor del corazón: HH:MM en la esquina de arriba a la izquierda.
static void clock_uniforms(struct output *ho, double t) {
	glUniform1f(glGetUniformLocation(prog_scene, "uClock"), opt_clock && ho);
	if (!opt_clock || !ho) return;
	time_t now = time(NULL); struct tm tm; localtime_r(&now, &tm);
	int hr = tm.tm_hour;
	if (opt_clock_format == 12) { hr %= 12; if (!hr) hr = 12; }
	int g[5] = { hr / 10, hr % 10, 10, tm.tm_min / 10, tm.tm_min % 10 };
	if (opt_clock_format == 12 && hr < 10) g[0] = -1; // 4:31, sin cero delante
	float H = ho->h * opt_clock_size / 100.f, sc = H / CINK;           // px de pantalla por px de casilla
	float cx[5], x = 0;
	for (int i = 0; i < 5; i++) {
		if (g[i] < 0) { cx[i] = -1e5f; continue; }
		float adv = g[i] == 10 ? H * .26f : H * .5f;
		cx[i] = x + adv * .5f; x += adv + (i < 4 ? H * .1f : 0);
	}
	float m = ho->h * .05f;
	bool right = strstr(opt_clock_corner, "right") != NULL, bottom = strstr(opt_clock_corner, "bottom") != NULL;
	float ox = ho->x + (right ? ho->w - m - x : m) + 10 * sinf(t * .011f);
	float oy = ho->y + (bottom ? ho->h - m - H * 1.1f : m) + 8 * cosf(t * .013f);
	float c4[20], d3[45];
	for (int i = 0; i < 5; i++) {
		c4[i * 4] = cx[i]; c4[i * 4 + 1] = g[i]; c4[i * 4 + 2] = 0; c4[i * 4 + 3] = 0;
		for (int k = 0; k < 3; k++) {
			float *d = clock_drip[g[i] < 0 ? 0 : g[i]][k];
			d3[(i * 3 + k) * 3] = cx[i] + (d[0] - CW * .5f) * sc;
			d3[(i * 3 + k) * 3 + 1] = (d[1] - (CBASE - CINK)) * sc;
			d3[(i * 3 + k) * 3 + 2] = d[0] >= 0 && g[i] >= 0;
		}
	}
	glUniform1f(glGetUniformLocation(prog_scene, "uClkF"), ho->y + ho->h - oy); // suelo (borde de abajo)
	glUniform2f(glGetUniformLocation(prog_scene, "uClkO"), ox, oy);
	glUniform3f(glGetUniformLocation(prog_scene, "uClkS"), CW * sc, CH * sc, (CBASE - CINK) * sc);
	glUniform1f(glGetUniformLocation(prog_scene, "uClkH"), H);
	glUniform2f(glGetUniformLocation(prog_scene, "uClkW"), x, 1.f / 11.f);
	glUniform4fv(glGetUniformLocation(prog_scene, "uClkC"), 5, c4);
	glUniform3fv(glGetUniformLocation(prog_scene, "uDrip"), 15, d3);
	glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, clock_tex);
	glUniform1i(glGetUniformLocation(prog_scene, "uClk"), 1);
}

// ---------------------------------------------------------------- render
static struct output *heart_output(void) {
	struct output *o, *first = NULL;
	wl_list_for_each(o, &outputs, link) {
		if (!strcmp(o->name, opt_heart)) return o;
		if (!first) first = o;
	}
	return first;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t t) {
	((struct output *)data)->frame_pending = false;
	wl_callback_destroy(cb);
}
static const struct wl_callback_listener frame_listener = { frame_done };

static void render(struct output *o, double t, struct output *ho) {
	if (!o->configured || o->frame_pending) return;
	eglMakeCurrent(edpy, o->es, o->es, ectx);

	float R = ho ? ho->h * 0.47f : 600.f; // media anchura de la imagen en pantalla
	float hx = ho ? ho->x + ho->w * 0.5f : 0, hy = ho ? ho->y + ho->h * 0.5f : 0;
	hx += 8 * sin(t * 0.021); hy += 8 * cos(t * 0.017); // deriva lenta, nada queda fijo
	float sx = floorf(3 + 3 * sinf(t * 0.013f)), sy = floorf(3 + 3 * cosf(t * 0.017f));

	glBindFramebuffer(GL_FRAMEBUFFER, o->fbo);
	glViewport(0, 0, o->gw, o->gh);
	glUseProgram(prog_scene);
	glUniform1f(glGetUniformLocation(prog_scene, "uT"), t);
	glUniform1f(glGetUniformLocation(prog_scene, "uPeriod"), 60.0 / opt_bpm);
	glUniform1f(glGetUniformLocation(prog_scene, "uSpeed"), opt_speed);
	glUniform1f(glGetUniformLocation(prog_scene, "uHeartOn"), o == ho);
	glUniform1f(glGetUniformLocation(prog_scene, "uR"), R);
	glUniform2f(glGetUniformLocation(prog_scene, "uOrigin"), o->x, o->y);
	glUniform2f(glGetUniformLocation(prog_scene, "uCell"), cell_w, cell_h);
	glUniform2f(glGetUniformLocation(prog_scene, "uShift"), sx, sy);
	glUniform2f(glGetUniformLocation(prog_scene, "uHeart"), hx, hy);
	glUniform1f(glGetUniformLocation(prog_scene, "uTilt"), opt_tilt * M_PI / 180.0);
	glUniform1f(glGetUniformLocation(prog_scene, "uHasImg"), has_img);
	glUniform1f(glGetUniformLocation(prog_scene, "uVes"), opt_vessels);
	double e = open_val; // aceleración del desgarro
	glUniform1f(glGetUniformLocation(prog_scene, "uOpen"), e * e * (3 - 2 * e));
	glUniform1f(glGetUniformLocation(prog_scene, "uOpenT"), open_start < 0 ? 0 : t - open_start);
	glUniform1f(glGetUniformLocation(prog_scene, "uLen"), pw_chars);
	glUniform1f(glGetUniformLocation(prog_scene, "uWrong"), (mono() - t0) - wrong_at);
	glUniform1f(glGetUniformLocation(prog_scene, "uLock"), opt_lock);
	glUniform1f(glGetUniformLocation(prog_scene, "uClkBack"), t - closed_at);  // desde que el corazón se cerró
	glUniform1f(glGetUniformLocation(prog_scene, "uClkPrev"), melt_dur);       // cuánto estuvo abierto
	glUniform1f(glGetUniformLocation(prog_scene, "uFloor"), ho ? ho->y + ho->h : 1e9); // suelo: borde de abajo del monitor del corazón
	glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, img_tex);
	glUniform1i(glGetUniformLocation(prog_scene, "uImg"), 0);
	clock_uniforms(o == ho ? ho : NULL, t);
	glDrawArrays(GL_TRIANGLES, 0, 3);

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, o->sw, o->sh);
	glUseProgram(prog_glyph);
	glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, o->tex);
	glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, atlas_tex);
	glUniform1i(glGetUniformLocation(prog_glyph, "uScene"), 0);
	glUniform1i(glGetUniformLocation(prog_glyph, "uAtlas"), 1);
	glUniform2f(glGetUniformLocation(prog_glyph, "uCell"), cell_w, cell_h);
	glUniform2f(glGetUniformLocation(prog_glyph, "uShift"), sx, sy);
	glUniform1f(glGetUniformLocation(prog_glyph, "uResY"), o->sh);
	glUniform1f(glGetUniformLocation(prog_glyph, "uFade"), fmin(1.0, t / 0.6));
	glDrawArrays(GL_TRIANGLES, 0, 3);

	struct wl_callback *cb = wl_surface_frame(o->surf);
	wl_callback_add_listener(cb, &frame_listener, o);
	o->frame_pending = true;
	eglSwapBuffers(edpy, o->es);
}

// ---------------------------------------------------------------- layer surface
static void setup_surface(struct output *o, uint32_t w, uint32_t h) {
	if (!w || !h) return;
	o->sw = w; o->sh = h;
	if (!o->ewin) {
		o->ewin = wl_egl_window_create(o->surf, w, h);
		o->es = eglCreateWindowSurface(edpy, ecfg, (EGLNativeWindowType)o->ewin, NULL);
		eglMakeCurrent(edpy, o->es, o->es, ectx);
		eglSwapInterval(edpy, 0);
	} else {
		wl_egl_window_resize(o->ewin, w, h, 0, 0);
		eglMakeCurrent(edpy, o->es, o->es, ectx);
	}
	o->gw = (w + 6) / cell_w + 2; o->gh = (h + 6) / cell_h + 2;
	if (!o->fbo) { glGenFramebuffers(1, &o->fbo); glGenTextures(1, &o->tex); }
	glBindTexture(GL_TEXTURE_2D, o->tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, o->gw, o->gh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glBindFramebuffer(GL_FRAMEBUFFER, o->fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, o->tex, 0);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	o->configured = true;
}
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h) {
	zwlr_layer_surface_v1_ack_configure(l, serial);
	setup_surface(data, w, h);
}
static void lock_configure(void *data, struct ext_session_lock_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h) {
	ext_session_lock_surface_v1_ack_configure(l, serial);
	setup_surface(data, w, h);
}
static const struct ext_session_lock_surface_v1_listener lock_surface_listener = { lock_configure };
static void lock_locked(void *d, struct ext_session_lock_v1 *l) {}
static void lock_finished(void *d, struct ext_session_lock_v1 *l) {
	fprintf(stderr, NAME ": the compositor refused the lock (another locker running?)\n");
	running = false;
}
static const struct ext_session_lock_v1_listener lock_listener = { lock_locked, lock_finished };
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l) { running = false; }
static const struct zwlr_layer_surface_v1_listener layer_listener = { layer_configure, layer_closed };

static void output_destroy(struct output *o) {
	if (o->es) { eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ectx); eglDestroySurface(edpy, o->es); }
	if (o->fbo) { glDeleteFramebuffers(1, &o->fbo); glDeleteTextures(1, &o->tex); }
	if (o->ewin) wl_egl_window_destroy(o->ewin);
	if (o->layer) zwlr_layer_surface_v1_destroy(o->layer);
	if (o->lsurf) ext_session_lock_surface_v1_destroy(o->lsurf);
	if (o->surf) wl_surface_destroy(o->surf);
	if (o->xdg) zxdg_output_v1_destroy(o->xdg);
	wl_output_release(o->wl);
	wl_list_remove(&o->link);
	free(o);
}

static void create_surface(struct output *o) {
	o->surf = wl_compositor_create_surface(compositor);
	if (opt_lock) {
		o->lsurf = ext_session_lock_v1_get_lock_surface(session_lock, o->surf, o->wl);
		ext_session_lock_surface_v1_add_listener(o->lsurf, &lock_surface_listener, o);
		return;
	}
	o->layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, o->surf, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, NAME);
	zwlr_layer_surface_v1_set_anchor(o->layer, 15);
	zwlr_layer_surface_v1_set_exclusive_zone(o->layer, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(o->layer, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
	zwlr_layer_surface_v1_add_listener(o->layer, &layer_listener, o);
	wl_surface_commit(o->surf);
}

// ---------------------------------------------------------------- salidas
static void xo_pos(void *d, struct zxdg_output_v1 *x, int32_t px, int32_t py) { struct output *o = d; o->x = px; o->y = py; }
static void xo_size(void *d, struct zxdg_output_v1 *x, int32_t w, int32_t h) { struct output *o = d; o->w = w; o->h = h; }
static void xo_done(void *d, struct zxdg_output_v1 *x) {}
static void xo_name(void *d, struct zxdg_output_v1 *x, const char *n) { struct output *o = d; if (!o->name[0]) snprintf(o->name, sizeof o->name, "%s", n); }
static void xo_desc(void *d, struct zxdg_output_v1 *x, const char *s) {}
static const struct zxdg_output_v1_listener xo_listener = { xo_pos, xo_size, xo_done, xo_name, xo_desc };

static void wo_geom(void *d, struct wl_output *w, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp, const char *mk, const char *md, int32_t tr) {}
static void wo_mode(void *d, struct wl_output *w, uint32_t f, int32_t mw, int32_t mh, int32_t r) {}
static void wo_done(void *d, struct wl_output *w) {}
static void wo_scale(void *d, struct wl_output *w, int32_t s) {}
static void wo_name(void *d, struct wl_output *w, const char *n) { struct output *o = d; snprintf(o->name, sizeof o->name, "%s", n); }
static void wo_desc(void *d, struct wl_output *w, const char *s) {}
static const struct wl_output_listener wo_listener = { wo_geom, wo_mode, wo_done, wo_scale, wo_name, wo_desc };

// ---------------------------------------------------------------- entrada
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t sz) {
	if (!opt_lock || f != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) { close(fd); return; }
	char *map = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED) return;
	if (!xkb_ctx) xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *km = xkb_keymap_new_from_string(xkb_ctx, map, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, sz);
	if (!km) return;
	if (xkb_st) xkb_state_unref(xkb_st);
	if (xkb_km) xkb_keymap_unref(xkb_km);
	xkb_km = km; xkb_st = xkb_state_new(km);
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) {
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED) return;
	if (opt_lock) lock_key(key); else quit();
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { if (xkb_st) xkb_state_update_mask(xkb_st, a, b, c, 0, 0, g); }
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) {}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static void pt_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { wl_pointer_set_cursor(p, s, NULL, 0, 0); }
static void pt_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {}
static void pt_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {}
static void pt_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { if (st == WL_POINTER_BUTTON_STATE_PRESSED && !opt_lock) quit(); }
static void pt_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {}
static void pt_frame(void *d, struct wl_pointer *p) {}
static void pt_asrc(void *d, struct wl_pointer *p, uint32_t s) {}
static void pt_astop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {}
static void pt_adisc(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {}
static const struct wl_pointer_listener pt_listener = { pt_enter, pt_leave, pt_motion, pt_button, pt_axis, pt_frame, pt_asrc, pt_astop, pt_adisc };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !pointer) { pointer = wl_seat_get_pointer(s); wl_pointer_add_listener(pointer, &pt_listener, NULL); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !keyboard) { keyboard = wl_seat_get_keyboard(s); wl_keyboard_add_listener(keyboard, &kb_listener, NULL); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) {}
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

// ---------------------------------------------------------------- registro
static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	if (!strcmp(iface, wl_compositor_interface.name)) compositor = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name)) layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
	else if (!strcmp(iface, ext_session_lock_manager_v1_interface.name)) lock_mgr = wl_registry_bind(r, name, &ext_session_lock_manager_v1_interface, 1);
	else if (!strcmp(iface, zxdg_output_manager_v1_interface.name)) xdg_mgr = wl_registry_bind(r, name, &zxdg_output_manager_v1_interface, ver < 3 ? ver : 3);
	else if (!strcmp(iface, wl_seat_interface.name) && !seat) { seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(seat, &seat_listener, NULL); }
	else if (!strcmp(iface, wl_output_interface.name)) {
		struct output *o = calloc(1, sizeof *o);
		o->gname = name;
		o->wl = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4);
		wl_output_add_listener(o->wl, &wo_listener, o);
		wl_list_insert(outputs.prev, &o->link);
		if (xdg_mgr) { o->xdg = zxdg_output_manager_v1_get_xdg_output(xdg_mgr, o->wl); zxdg_output_v1_add_listener(o->xdg, &xo_listener, o); }
		if (started) create_surface(o); // monitor conectado con el salvapantallas ya puesto
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
	struct output *o, *tmp;
	wl_list_for_each_safe(o, tmp, &outputs, link) if (o->gname == name) output_destroy(o);
}
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

// ---------------------------------------------------------------- main
// ---------------------------------------------------------------- ajustes (~/.config/heartbeat-ascii-screensaver/heartbeat-ascii-screensaver.conf)
static double opt_minutes = 20;
static bool opt_media = true, opt_games = true, opt_fullscreen = true, opt_pads = true;
static char opt_gamelist[512] = "gamescope, eden, ryujinx, rpcs3, pcsx2, dolphin-emu, retroarch, cemu, shadps4";
static char opt_ignore[512] = "glasslauncher";
static char conf_path[1024];

static const char *CONF_TEMPLATE =
"# heartbeat-ascii-screensaver settings.\n"
"# Change the value after \"=\" and save. It applies the next time the screensaver starts\n"
"# (the idle time applies right away). Lines starting with # are comments.\n"
"\n"
"# --- When it starts by itself -----------------------------------------------------\n"
"\n"
"# Minutes without touching mouse, keyboard or gamepad. 0 = never by itself (only Super+L).\n"
"minutes = 20\n"
"\n"
"# Don't start while music or a video is playing (any player or the browser).\n"
"respect_media = true\n"
"\n"
"# Don't start while a game is running (Steam games and the list below).\n"
"respect_games = true\n"
"\n"
"# Don't start while a window is fullscreen.\n"
"respect_fullscreen = true\n"
"\n"
"# Count gamepads as activity (playing with only a gamepad won't start it),\n"
"# and close the screensaver when a gamepad button is pressed (only without password).\n"
"watch_gamepads = true\n"
"\n"
"# Programs that count as games, comma separated.\n"
"games = gamescope, eden, ryujinx, rpcs3, pcsx2, dolphin-emu, retroarch, cemu, shadps4\n"
"\n"
"# Programs launched through Steam that are NOT games.\n"
"not_games = glasslauncher\n"
"\n"
"# --- Password ---------------------------------------------------------------------\n"
"\n"
"# true = your user password is needed to close it (a real session lock).\n"
"# The first key tears the heart open and already counts (Space or Enter only open it,\n"
"# without typing); it unlocks as soon as the\n"
"# password is right, no Enter needed. Escape clears. false = any key or click closes it.\n"
"require_password = false\n"
"\n"
"# --- Look -------------------------------------------------------------------------\n"
"\n"
"# Monitor where the heart beats (the others only show the waves). If it isn't\n"
"# connected, the first monitor is used. List them with: hyprctl monitors\n"
"heart_monitor = DP-2\n"
"\n"
"# Beats per minute.\n"
"bpm = 66\n"
"\n"
"# Wave speed (pixels per second).\n"
"wave_speed = 650\n"
"\n"
"# Heart tilt in degrees (positive = leaning right, 0 = upright).\n"
"tilt = 20\n"
"\n"
"# Character size in pixels (smaller = more detail).\n"
"font_size = 10\n"
"\n"
"# Frames per second (30 uses half the power; 60 is smoother).\n"
"fps = 60\n"
"\n"
"# Clock on the heart monitor, with blood dripping from the digits.\n"
"clock = false\n"
"\n"
"# Clock height, in % of the monitor height.\n"
"clock_size = 20\n"
"\n"
"# Corner: top-left, top-right, bottom-left or bottom-right.\n"
"clock_corner = top-left\n"
"\n"
"# 24 (16:05) or 12 (4:05) hour format.\n"
"clock_format = 24\n"
"\n"
"# Heart image (red drawing on black). Empty = the bundled one.\n"
"image =\n"
"\n"
"# Blood vessels with flowing blood. They are traced by hand for the bundled drawing:\n"
"# set false if you use your own image.\n"
"vessels = true\n";

static char *trim(char *s) {
	while (*s == ' ' || *s == '\t') s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
	return s;
}
static bool yes(const char *v) { return !strcasecmp(v, "si") || !strcasecmp(v, "sí") || !strcasecmp(v, "yes") || !strcmp(v, "1") || !strcasecmp(v, "true"); }

// Reescribe el .conf en inglés con los valores actuales (para los .conf antiguos en castellano).
static void write_config(void) {
	char bak[1100]; snprintf(bak, sizeof bak, "%s.old", conf_path);
	rename(conf_path, bak);
	FILE *w = fopen(conf_path, "w");
	if (!w) return;
	const char *p = CONF_TEMPLATE;
	while (*p) {
		const char *e = strchr(p, '\n'); size_t n = e ? (size_t)(e - p) : strlen(p);
		char line[600]; snprintf(line, sizeof line, "%.*s", (int)n, p);
		char key[64] = "";
		if (line[0] != '#' && strchr(line, '=')) sscanf(line, "%63[a-z_]", key);
		#define B(x) ((x) ? "true" : "false")
		if (!strcmp(key, "minutes")) fprintf(w, "minutes = %g\n", opt_minutes);
		else if (!strcmp(key, "respect_media")) fprintf(w, "respect_media = %s\n", B(opt_media));
		else if (!strcmp(key, "respect_games")) fprintf(w, "respect_games = %s\n", B(opt_games));
		else if (!strcmp(key, "respect_fullscreen")) fprintf(w, "respect_fullscreen = %s\n", B(opt_fullscreen));
		else if (!strcmp(key, "watch_gamepads")) fprintf(w, "watch_gamepads = %s\n", B(opt_pads));
		else if (!strcmp(key, "games")) fprintf(w, "games = %s\n", opt_gamelist);
		else if (!strcmp(key, "not_games")) fprintf(w, "not_games = %s\n", opt_ignore);
		else if (!strcmp(key, "require_password")) fprintf(w, "require_password = %s\n", B(opt_lock));
		else if (!strcmp(key, "heart_monitor")) fprintf(w, "heart_monitor = %s\n", opt_heart);
		else if (!strcmp(key, "bpm")) fprintf(w, "bpm = %g\n", opt_bpm);
		else if (!strcmp(key, "wave_speed")) fprintf(w, "wave_speed = %g\n", opt_speed);
		else if (!strcmp(key, "tilt")) fprintf(w, "tilt = %g\n", opt_tilt);
		else if (!strcmp(key, "font_size")) fprintf(w, "font_size = %d\n", opt_font_px);
		else if (!strcmp(key, "fps")) fprintf(w, "fps = %g\n", opt_fps);
		else if (!strcmp(key, "clock")) fprintf(w, "clock = %s\n", B(opt_clock));
		else if (!strcmp(key, "clock_size")) fprintf(w, "clock_size = %g\n", opt_clock_size);
		else if (!strcmp(key, "clock_corner")) fprintf(w, "clock_corner = %s\n", opt_clock_corner);
		else if (!strcmp(key, "clock_format")) fprintf(w, "clock_format = %d\n", opt_clock_format);
		else if (!strcmp(key, "vessels")) fprintf(w, "vessels = %s\n", B(opt_vessels));
		else if (!strcmp(key, "image")) fprintf(w, "image =%s%s\n", opt_image ? " " : "", opt_image ? opt_image : "");
		else fprintf(w, "%s\n", line);
		#undef B
		if (!e) break;
		p = e + 1;
	}
	fclose(w);
}

static void load_config(void) {
	const char *xc = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
	char dir[480];
	char base[400];
	if (xc) snprintf(base, sizeof base, "%s", xc); else snprintf(base, sizeof base, "%s/.config", home ? home : "");
	snprintf(dir, sizeof dir, "%s/" NAME, base);
	snprintf(conf_path, sizeof conf_path, "%s/" NAME ".conf", dir);
	FILE *f = fopen(conf_path, "r");
	bool imported = false;
	if (!f) { // antes se llamaba latido: se trae su archivo de ajustes
		char old[600]; snprintf(old, sizeof old, "%s/latido/latido.conf", base);
		FILE *o = fopen(old, "r");
		if (o) {
			mkdir(dir, 0755);
			FILE *w = fopen(conf_path, "w");
			if (w) { char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, o))) fwrite(b, 1, n, w); fclose(w); }
			fclose(o);
			f = fopen(conf_path, "r");
			imported = true;
		}
	}
	if (!f) {
		mkdir(dir, 0755);
		FILE *w = fopen(conf_path, "w");
		if (w) { fputs(CONF_TEMPLATE, w); fclose(w); }
		return;
	}
	static char store[16][512]; int si = 0; // valores de texto que deben vivir
	char line[1024];
	bool spanish = false;
	while (fgets(line, sizeof line, f)) {
		char *l = trim(line);
		if (!strncmp(l, "minutos", 7)) spanish = true;
		if (!*l || *l == '#') continue;
		char *eq = strchr(l, '=');
		if (!eq) continue;
		*eq = 0;
		char *k = trim(l), *v = trim(eq + 1);
		if ((!strcmp(k, "minutes") || !strcmp(k, "minutos"))) opt_minutes = atof(v);
		else if ((!strcmp(k, "respect_media") || !strcmp(k, "respetar_reproduccion"))) opt_media = yes(v);
		else if ((!strcmp(k, "respect_games") || !strcmp(k, "respetar_juegos"))) opt_games = yes(v);
		else if ((!strcmp(k, "respect_fullscreen") || !strcmp(k, "respetar_pantalla_completa"))) opt_fullscreen = yes(v);
		else if ((!strcmp(k, "watch_gamepads") || !strcmp(k, "vigilar_mandos"))) opt_pads = yes(v);
		else if (!strcmp(k, "require_password") || !strcmp(k, "pedir_contrasena") || !strcmp(k, "pedir_contraseña")) opt_lock = yes(v);
		else if ((!strcmp(k, "games") || !strcmp(k, "juegos"))) snprintf(opt_gamelist, sizeof opt_gamelist, "%s", v);
		else if ((!strcmp(k, "not_games") || !strcmp(k, "no_son_juegos"))) snprintf(opt_ignore, sizeof opt_ignore, "%s", v);
		else if ((!strcmp(k, "heart_monitor") || !strcmp(k, "monitor_corazon")) && *v && si < 16) opt_heart = strcpy(store[si++], v);
		else if ((!strcmp(k, "bpm") || !strcmp(k, "latidos")) && atof(v) > 0) opt_bpm = atof(v);
		else if ((!strcmp(k, "wave_speed") || !strcmp(k, "velocidad_ondas")) && atof(v) > 0) opt_speed = atof(v);
		else if ((!strcmp(k, "tilt") || !strcmp(k, "inclinacion"))) opt_tilt = atof(v);
		else if ((!strcmp(k, "font_size") || !strcmp(k, "tamano_letra")) && atoi(v) >= 6) opt_font_px = atoi(v);
		else if (!strcmp(k, "fps") && atof(v) >= 10) opt_fps = atof(v);
		else if (!strcmp(k, "vessels")) opt_vessels = yes(v);
		else if (!strcmp(k, "clock")) opt_clock = yes(v);
		else if (!strcmp(k, "clock_size") && atof(v) >= 3 && atof(v) <= 60) opt_clock_size = atof(v);
		else if (!strcmp(k, "clock_corner")) snprintf(opt_clock_corner, sizeof opt_clock_corner, "%s", v);
		else if (!strcmp(k, "clock_format")) opt_clock_format = atoi(v) == 12 ? 12 : 24;
		else if (!strcmp(k, "clock_font") && *v && si < 16) opt_clock_font = strcpy(store[si++], v);
		else if ((!strcmp(k, "image") || !strcmp(k, "imagen")) && *v && si < 16) opt_image = strcpy(store[si++], v);
	}
	fclose(f);
	if (spanish || imported) write_config(); // .conf antiguo en castellano → en inglés, con los mismos valores
}

// ---------------------------------------------------------------- vigilante (--daemon)
// Salta tras `minutos` sin actividad. El aviso de inactividad de Wayland ya respeta a quien pide
// mantener la pantalla (vídeos); además: reproducción (MPRIS), juegos, pantalla completa y mandos.
static struct ext_idle_notifier_v1 *idle_notifier;
static struct ext_idle_notification_v1 *idle_note;
static bool is_idle;
static double last_pad;

static bool dbg;
static void idled(void *d, struct ext_idle_notification_v1 *n) { is_idle = true; if (dbg) fprintf(stderr, NAME ": idle\n"); }
static void resumed(void *d, struct ext_idle_notification_v1 *n) { is_idle = false; if (dbg) fprintf(stderr, NAME ": active\n"); }
static const struct ext_idle_notification_v1_listener idle_listener = { idled, resumed };

static void d_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
	if (!strcmp(iface, wl_seat_interface.name) && !seat) seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (!strcmp(iface, ext_idle_notifier_v1_interface.name)) idle_notifier = wl_registry_bind(r, name, &ext_idle_notifier_v1_interface, 1);
}
static void d_remove(void *d, struct wl_registry *r, uint32_t name) {}
static const struct wl_registry_listener d_reg = { d_global, d_remove };

static void arm_idle(void) {
	if (idle_note) { ext_idle_notification_v1_destroy(idle_note); idle_note = NULL; }
	is_idle = false;
	if (opt_minutes <= 0) return;
	idle_note = ext_idle_notifier_v1_get_idle_notification(idle_notifier, (uint32_t)(opt_minutes * 60000), seat);
	ext_idle_notification_v1_add_listener(idle_note, &idle_listener, NULL);
}

static bool cmd_has(const char *cmd, const char *needle) {
	FILE *p = popen(cmd, "r");
	if (!p) return false;
	char buf[4096]; bool hit = false;
	while (fgets(buf, sizeof buf, p)) if (strstr(buf, needle)) hit = true;
	pclose(p);
	return hit;
}
static bool in_list(const char *list, const char *s) { // s contiene alguno de la lista (comas)
	char tmp[512]; snprintf(tmp, sizeof tmp, "%s", list);
	for (char *t = strtok(tmp, ","); t; t = strtok(NULL, ",")) {
		t = trim(t);
		if (*t && strcasestr(s, t)) return true;
	}
	return false;
}
static bool game_running(void) {
	DIR *dp = opendir("/proc");
	if (!dp) return false;
	struct dirent *e; bool hit = false;
	while (!hit && (e = readdir(dp))) {
		if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
		char p[300], buf[2048]; snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
		int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) continue;
		ssize_t n = read(fd, buf, sizeof buf - 1); close(fd);
		if (n <= 0) continue;
		for (ssize_t i = 0; i < n; i++) if (!buf[i]) buf[i] = ' ';
		buf[n] = 0;
		if (in_list(opt_ignore, buf)) continue;
		if (strstr(buf, "SteamLaunch AppId=")) hit = true;      // juego lanzado por Steam
		else {                                                  // nombre del programa en la lista
			char *sp = strchr(buf, ' '); if (sp) *sp = 0;
			char *base = strrchr(buf, '/'); base = base ? base + 1 : buf;
			if (in_list(opt_gamelist, base)) hit = true;
		}
	}
	closedir(dp);
	return hit;
}
static const char *blocked(void) {
	if (opt_pads && mono() - last_pad < opt_minutes * 60) return "gamepad in use";
	if (opt_media && cmd_has("playerctl -a status 2>/dev/null", "Playing")) return "media playing";
	if (opt_fullscreen && cmd_has("hyprctl -j activewindow 2>/dev/null", "\"fullscreen\": 2")) return "fullscreen window";
	if (opt_fullscreen && cmd_has("hyprctl -j activewindow 2>/dev/null", "\"fullscreen\": 1")) return "fullscreen window";
	if (opt_games && game_running()) return "game running";
	return NULL;
}

#define MAXPADS 8
static int pads[MAXPADS], npads;
static void scan_pads(void) {
	for (int i = 0; i < npads; i++) close(pads[i]);
	npads = 0;
	if (!opt_pads) return;
	for (int i = 0; i < 16 && npads < MAXPADS; i++) {
		char p[32]; snprintf(p, sizeof p, "/dev/input/js%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd >= 0) pads[npads++] = fd;
	}
}

static int daemon_main(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char lockp[512]; snprintf(lockp, sizeof lockp, "%s/" NAME "-daemon.lock", rt ? rt : "/tmp");
	int lfd = open(lockp, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB)) { fprintf(stderr, NAME ": the daemon is already running\n"); return 0; }
	signal(SIGCHLD, SIG_IGN); // sin zombis
	dbg = getenv("HEARTBEAT_DEBUG") || getenv("LATIDO_DEBUG");

	dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, NAME ": no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &d_reg, NULL);
	wl_display_roundtrip(dpy);
	if (!idle_notifier || !seat) { fprintf(stderr, NAME ": the compositor has no ext-idle-notify\n"); return 1; }

	struct stat st; time_t conf_mtime = 0;
	if (!stat(conf_path, &st)) conf_mtime = st.st_mtime;
	arm_idle();
	scan_pads();
	last_pad = -1e9;
	pid_t child = 0;
	double last_check = 0, last_scan = mono();

	int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	struct itimerspec its = { { 5, 0 }, { 5, 0 } };
	timerfd_settime(tfd, 0, &its, NULL);

	for (;;) {
		while (wl_display_prepare_read(dpy) != 0) wl_display_dispatch_pending(dpy);
		wl_display_flush(dpy);
		struct pollfd pf[2 + MAXPADS] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { tfd, POLLIN, 0 } };
		for (int i = 0; i < npads; i++) pf[2 + i] = (struct pollfd){ pads[i], POLLIN, 0 };
		if (poll(pf, 2 + npads, -1) < 0 && errno != EINTR) { wl_display_cancel_read(dpy); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
		if (pf[0].revents & (POLLERR | POLLHUP)) break;
		if (wl_display_dispatch_pending(dpy) < 0) break;

		bool alive = child > 0 && kill(child, 0) == 0;
		if (!alive) child = 0;
		for (int i = 0; i < npads; i++) {
			if (pf[2 + i].revents & (POLLERR | POLLHUP)) { last_scan = 0; continue; }
			if (!(pf[2 + i].revents & POLLIN)) continue;
			struct { uint32_t time; int16_t value; uint8_t type, number; } ev;
			bool real = false;
			while (read(pads[i], &ev, sizeof ev) == sizeof ev) if (!(ev.type & 0x80)) real = true; // 0x80 = estado inicial
			if (!real) continue;
			last_pad = mono();
			if (child && !opt_lock) kill(child, SIGTERM); // un botón del mando quita el salvapantallas (sin contraseña)
		}
		if (pf[1].revents & POLLIN) {
			uint64_t x; if (read(tfd, &x, sizeof x) < 0) {}
			if (!stat(conf_path, &st) && st.st_mtime != conf_mtime) {
				conf_mtime = st.st_mtime;
				load_config();
				arm_idle();
				last_scan = 0;
			}
			if (mono() - last_scan > 60) { scan_pads(); last_scan = mono(); } // mandos conectados después
		}
		if (is_idle && !child && mono() - last_check >= 15) {
			last_check = mono();
			const char *why = blocked();
			if (dbg) fprintf(stderr, NAME ": %s\n", why ? why : "starting");
			if (!why) {
				child = fork();
				if (child == 0) {
					setsid();
					execl("/proc/self/exe", NAME, (char *)NULL);
					_exit(127);
				}
				if (child < 0) child = 0;
			}
		}
	}
	return 0;
}

static void usage(void) {
	puts(NAME "            show the screensaver now");
	puts(NAME " --daemon   start it after the idle time in " NAME ".conf");
	puts("options: [--lock|--no-lock] [--heart OUTPUT] [--fps N] [--bpm N] [--speed PX/S] [--font PATTERN|PATH]");
	puts("         [--font-size PX] [--image PNG] [--tilt DEGREES] [--clock true|false] [--timeout S]");
	puts("settings: ~/.config/" NAME "/" NAME ".conf");
	exit(0);
}

int main(int argc, char **argv) {
	load_config(); // el .conf; lo de la línea de órdenes manda sobre él
	bool daemon = false;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "-h") || !strcmp(a, "--help")) usage();
		else if (!strcmp(a, "--daemon")) { daemon = true; continue; }
		else if (!strcmp(a, "--lock")) { opt_lock = true; continue; }
		else if (!strcmp(a, "--no-lock")) { opt_lock = false; continue; }
		else if (!v) usage();
		else if (!strcmp(a, "--heart")) opt_heart = v;
		else if (!strcmp(a, "--fps")) opt_fps = atof(v);
		else if (!strcmp(a, "--bpm")) opt_bpm = atof(v);
		else if (!strcmp(a, "--speed")) opt_speed = atof(v);
		else if (!strcmp(a, "--font")) opt_font = v;
		else if (!strcmp(a, "--font-size")) opt_font_px = atoi(v);
		else if (!strcmp(a, "--timeout")) opt_timeout = atof(v);
		else if (!strcmp(a, "--image")) opt_image = v;
		else if (!strcmp(a, "--tilt")) opt_tilt = atof(v);
		else if (!strcmp(a, "--clock")) opt_clock = yes(v);
		else usage();
		i++;
	}

	if (daemon) return daemon_main();
	test_type = getenv("HEARTBEAT_TEST_TYPE"); if (!test_type) test_type = getenv("LATIDO_TEST_TYPE");
	if (getenv("HEARTBEAT_TEST_DELAY")) test_delay = atof(getenv("HEARTBEAT_TEST_DELAY"));
	if (getenv("HEARTBEAT_TEST_ESC")) test_esc = atof(getenv("HEARTBEAT_TEST_ESC"));
	signal(SIGCHLD, SIG_DFL); // el vigilante lo ignora y se hereda; aquí hace falta esperar a unix_chkpwd
	if (opt_lock) {
		struct passwd *pwd = getpwuid(getuid());
		if (!pwd) { fprintf(stderr, NAME ": unknown user\n"); return 1; }
		snprintf(user_name, sizeof user_name, "%s", pwd->pw_name);
		chk_efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
		pthread_t th; pthread_create(&th, NULL, checker, NULL); pthread_detach(th);
	}
	// una sola instancia
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char lockp[512]; snprintf(lockp, sizeof lockp, "%s/" NAME ".lock", rt ? rt : "/tmp");
	int lfd = open(lockp, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB)) return 0;

	t0 = mono();
	wl_list_init(&outputs);
	dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, NAME ": no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!compositor || !layer_shell) { fprintf(stderr, NAME ": the compositor has no layer-shell\n"); return 1; }
	struct output *o;
	wl_list_for_each(o, &outputs, link) if (!o->xdg && xdg_mgr) {
		o->xdg = zxdg_output_manager_v1_get_xdg_output(xdg_mgr, o->wl);
		zxdg_output_v1_add_listener(o->xdg, &xo_listener, o);
	}
	wl_display_roundtrip(dpy);

	edpy = eglGetDisplay((EGLNativeDisplayType)dpy);
	eglInitialize(edpy, NULL, NULL);
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLint cattr[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
	                   EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 0, EGL_NONE };
	EGLint nc;
	if (!eglChooseConfig(edpy, cattr, &ecfg, 1, &nc) || nc < 1) { fprintf(stderr, NAME ": no EGL config\n"); return 1; }
	EGLint xattr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	ectx = eglCreateContext(edpy, ecfg, EGL_NO_CONTEXT, xattr);
	eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ectx);
	prog_scene = link_prog(FS_SCENE);
	prog_glyph = link_prog(FS_GLYPH);
	build_atlas();
	load_image();
	if (opt_clock) build_clock();

	if (opt_lock) {
		if (!lock_mgr) { fprintf(stderr, NAME ": the compositor has no ext-session-lock\n"); return 1; }
		session_lock = ext_session_lock_manager_v1_lock(lock_mgr);
		ext_session_lock_v1_add_listener(session_lock, &lock_listener, NULL);
	}
	wl_list_for_each(o, &outputs, link) create_surface(o);
	started = true;
	wl_display_roundtrip(dpy);

	int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
	long ns = (long)(1e9 / (opt_fps > 1 ? opt_fps : 60));
	struct itimerspec its = { { ns / 1000000000, ns % 1000000000 }, { 0, 1 } };
	timerfd_settime(tfd, 0, &its, NULL);

	while (running) {
		while (wl_display_prepare_read(dpy) != 0) wl_display_dispatch_pending(dpy);
		wl_display_flush(dpy);
		struct pollfd pf[3] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { tfd, POLLIN, 0 }, { chk_efd, POLLIN, 0 } };
		if (poll(pf, 3, -1) < 0 && errno != EINTR) { wl_display_cancel_read(dpy); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
		if (pf[0].revents & (POLLERR | POLLHUP)) break;
		if (wl_display_dispatch_pending(dpy) < 0) break;
		if (pf[2].revents & POLLIN) {
			uint64_t x; if (read(chk_efd, &x, sizeof x) < 0) {}
			if (chk_ok) { unlock_ok = true; break; }
			if (fail_gen && fail_gen == enter_gen) { fail_gen = 0; wrong_at = mono() - t0; pw_clear(); }
		}
		if (pf[1].revents & POLLIN) {
			uint64_t exp; if (read(tfd, &exp, sizeof exp) < 0) {}
			double prev = now_t;
			now_t = mono() - t0;
			if (opt_timeout > 0 && now_t > opt_timeout) { unlock_ok = true; break; }
			if (opt_lock) {
				double dt = now_t - prev;
				if (test_type && now_t > test_delay && (size_t)pw_chars < strlen(test_type) && now_t - test_delay > pw_chars * 0.22 + 0.06 * sin(pw_chars * 2.7)) {
					pw[pwlen++] = test_type[pw_chars++]; // solo para pruebas (LATIDO_TEST_TYPE)
					if (open_target < 1) { open_target = 1; open_start = now_t; }
					last_key = mono();
				}
				if (test_esc > 0 && now_t > test_esc) { pw_clear(); open_target = 0; test_type = NULL; test_esc = -1; } // Esc simulado
				if (open_target > 0 && mono() - last_key > 25) { pw_clear(); open_target = 0; } // olvidado a medias
				if (open_val < open_target) open_val = fmin(open_target, open_val + dt / 1.7);
				else if (open_val > open_target) open_val = fmax(open_target, open_val - dt / 0.9);
				if (open_val == 0 && open_target == 0 && open_start >= 0) { melt_dur = now_t - open_start; open_start = -1; closed_at = now_t; }
			}
			struct output *ho = heart_output();
			wl_list_for_each(o, &outputs, link) render(o, now_t, ho);
		}
	}
	pw_clear();
	if (session_lock && unlock_ok) { // solo se desbloquea con la contraseña buena
		ext_session_lock_v1_unlock_and_destroy(session_lock);
		wl_display_roundtrip(dpy);
	}
	return 0; // el compositor limpia las superficies al cerrar la conexión
}

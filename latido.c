// latido — salvapantallas ASCII: un corazón que late en un monitor y ondas que cruzan todos.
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
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <wayland-client.h>
#include <wayland-egl.h>

#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"

#define LEVELS 64

// ---------------------------------------------------------------- opciones
static const char *opt_heart = "DP-2";
static double opt_fps = 60, opt_bpm = 66, opt_speed = 650, opt_timeout = 0;
static int opt_font_px = 12;
static const char *opt_font = "monospace:style=Bold";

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
static GLuint prog_scene, prog_glyph, atlas_tex;
static int cell_w, cell_h;

static double mono(void) {
	struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}
static bool input_armed(void) { return mono() - t0 > 0.35; }
static void quit(void) { if (input_armed()) running = false; }

// ---------------------------------------------------------------- shaders
static const char *VS =
	"#version 300 es\n"
	"void main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";

static const char *FS_SCENE =
"#version 300 es\n"
"precision highp float;\n"
"uniform float uT,uPeriod,uSpeed,uHeartOn,uR;\n"
"uniform vec2 uOrigin,uCell,uShift,uHeart;\n"
"out vec4 o;\n"
"const vec3 L=vec3(-.4762,.5821,.6595);\n"
"float hash(vec2 p){p=fract(p*vec2(123.34,456.21));p+=dot(p,p+45.32);return fract(p.x*p.y);}\n"
"float noise(vec2 p){vec2 i=floor(p),f=fract(p);vec2 u=f*f*(3.-2.*f);\n"
"  return mix(mix(hash(i),hash(i+vec2(1,0)),u.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1,1)),u.x),u.y);}\n"
"float fbm(vec2 p){float s=0.,a=.5;for(int i=0;i<4;i++){s+=a*noise(p);p=p*2.03+vec2(1.7,9.2);a*=.5;}return s/.9375;}\n"
"mat2 rot(float a){float c=cos(a),s=sin(a);return mat2(c,-s,s,c);}\n"
"float sdEl(vec2 p,vec2 r){float k0=length(p/r),k1=length(p/(r*r));return k0*(k0-1.)/k1;}\n"
"float smin(float a,float b,float k){float h=clamp(.5+.5*(b-a)/k,0.,1.);return mix(b,a,h)-k*h*(1.-h);}\n"
"\n"
"// ---- cuerpo: ventrículos inclinados (punta abajo a la derecha), base, aurícula derecha, orejuela izquierda\n"
"float gV,gA; // distancias a ventrículos y aurícula (para el surco coronario)\n"
"vec2 vfr(vec2 p){return rot(.55)*(p-vec2(.08,-.12));}\n"
"float body(vec2 p,float sys,float atr){\n"
"  vec2 v=vfr(p);\n"
"  if(v.y<0.)v.x*=1.+.6*(-v.y)/.72;\n"
"  gV=sdEl(v,vec2(.48,.72)*(1.-.035*sys));\n"
"  float base=sdEl(p-vec2(-.02,.33),vec2(.42,.25));\n"
"  gA=sdEl(p-vec2(-.41,.30),vec2(.26,.29)*(1.-.06*atr));\n"
"  float la=sdEl(rot(-.45)*(p-vec2(.44,.36)),vec2(.15,.075)*(1.-.08*atr));\n"
"  float d=smin(gV,base,.12);d=smin(d,gA,.07);return smin(d,la,.04);\n"
"}\n"
"\n"
"// ---- vasos: tubos con relieve\n"
"float tD,tS,tQ,tK;vec2 tN;\n"
"void tube(vec2 p,vec2 a,vec2 b,float ra,float rb,float s0,float k){\n"
"  vec2 pa=p-a,ba=b-a;float h=clamp(dot(pa,ba)/dot(ba,ba),0.,1.);\n"
"  float r=mix(ra,rb,h);vec2 off=pa-ba*h;float c=length(off),d=c-r;\n"
"  if(d<tD){tD=d;tS=s0+h*length(ba);tQ=c/r;tN=off/max(c,1e-5);tK=k;}}\n"
"void backVessels(vec2 p){tD=1e9;\n"
"  tube(p,vec2(-.40,.45),vec2(-.36,1.02),.10,.095,0.,2.);              // vena cava superior\n"
"  tube(p,vec2(-.12,.95),vec2(-.04,1.17),.12,.118,.62,0.);             // arco aórtico\n"
"  tube(p,vec2(-.04,1.17),vec2(.16,1.27),.118,.112,.85,0.);\n"
"  tube(p,vec2(.16,1.27),vec2(.36,1.19),.112,.106,1.07,0.);\n"
"  tube(p,vec2(.36,1.19),vec2(.47,.93),.106,.10,1.29,0.);              // aorta descendente\n"
"  tube(p,vec2(.47,.93),vec2(.49,.50),.10,.095,1.57,0.);\n"
"  tube(p,vec2(-.06,1.19),vec2(-.18,1.64),.07,.058,.92,0.);           // tronco braquiocefálico\n"
"  tube(p,vec2(.10,1.27),vec2(.11,1.68),.06,.05,1.02,0.);            // carótida\n"
"  tube(p,vec2(.27,1.25),vec2(.37,1.64),.06,.05,1.17,0.);}           // subclavia\n"
"void aortaAsc(vec2 p){tD=1e9;tube(p,vec2(-.05,.30),vec2(-.12,.96),.135,.122,0.,0.);}\n"
"void pulmonary(vec2 p){tD=1e9;\n"
"  tube(p,vec2(.11,.26),vec2(.21,.80),.125,.112,0.,1.);\n"
"  tube(p,vec2(.21,.80),vec2(.53,.88),.085,.075,.55,1.);}\n"
"\n"
"void shadeTube(float t,float ph,out float I,out vec3 col){\n"
"  float nz=sqrt(max(1.-tQ*tQ,0.));\n"
"  vec3 n=vec3(tN*tQ,nz);\n"
"  float dif=max(dot(n,L),0.),spec=pow(max(dot(reflect(-L,n),vec3(0,0,1)),0.),24.);\n"
"  float flow;\n"
"  if(tK<.5) flow=exp(-pow((tS-(ph-.06)*2.6)*6.,2.))*1.1+.22*(.5+.5*sin(tS*40.-t*7.));\n"
"  else if(tK<1.5) flow=exp(-pow((tS-(ph-.06)*1.6)*7.,2.))*.7+.15*(.5+.5*sin(tS*40.-t*5.));\n"
"  else flow=.22*(.5+.5*sin(tS*30.+t*3.));\n"
"  I=(.2+.5*dif+.4*spec+.5*flow)*(.35+.65*smoothstep(0.,.35,nz));\n"
"  vec3 c=tK<.5?vec3(1.,.07,.08):(tK<1.5?vec3(.66,.03,.24):vec3(.48,.02,.22));\n"
"  col=mix(c*.45,c,dif);col=mix(col,vec3(1.,.45,.3),clamp(clamp(flow-.2,0.,1.)*.8+spec*.5,0.,1.));\n"
"}\n"
"\n"
"void main(){\n"
"  vec2 cell=floor(gl_FragCoord.xy);\n"
"  vec2 gp=uOrigin+(cell+.5)*uCell-uShift;\n"
"  float t=uT,ph=fract(t/uPeriod);\n"
"  float lub=exp(-pow((ph-.05)/.045,2.)),dub=exp(-pow((ph-.30)/.04,2.)),beat=lub+.6*dub;\n"
"  float atr=exp(-pow((ph-.93)/.04,2.));\n"
"  // ondas: una por latido (y otra menor por el segundo tono), en coordenadas globales\n"
"  float D=length(gp-uHeart)+(fbm(gp*.0025+vec2(t*.05,0.))-.5)*70.;\n"
"  float ring=0.;\n"
"  for(int k=0;k<14;k++){\n"
"    float age=(ph-.05)*uPeriod+float(k)*uPeriod;if(age<0.)continue;\n"
"    float x=D-(uR*1.25+age*uSpeed),w=16.+age*6.,a=1.6/(1.+age*.45);\n"
"    ring+=a*(exp(-x*x/(w*w))+.35*exp(-pow((x+2.4*w)/(.9*w),2.)));\n"
"    float a2=age-.25*uPeriod;if(a2>0.){float x2=D-(uR*1.25+a2*uSpeed),w2=14.+a2*6.;ring+=.55*a*exp(-x2*x2/(w2*w2));}\n"
"  }\n"
"  // fondo: humo rojo que fluye y se deforma al pasar las ondas\n"
"  vec2 dir=(gp-uHeart)/max(length(gp-uHeart),1.);\n"
"  float n=fbm(gp*.004+vec2(t*.035,-t*.022)-dir*ring*.35);\n"
"  float n2=noise(gp*.02+vec2(0.,t*.6));\n"
"  float I=.13*smoothstep(.5,.95,n)+.05*n2*smoothstep(.45,.8,n)+.6*ring;\n"
"  vec3 col=mix(vec3(.35,0.,.04),vec3(1.,.06,.08),smoothstep(.1,.7,I));\n"
"  col=mix(col,vec3(1.,.38,.22),smoothstep(.75,1.3,ring)*.6);\n"
"  if(uHeartOn>.5){\n"
"    vec2 p=(gp-uHeart)/uR;p.y=-p.y;\n"
"    p/=1.+.055*lub+.03*dub;\n"
"    p=rot(.3)*(p-vec2(0.,.2))+vec2(0.,.2); // todo el conjunto en diagonal\n"
"    float d=body(p,lub+.5*dub,atr);\n"
"    I*=mix(.25,1.,smoothstep(1.0,1.9,length(p-vec2(.1,.45))));\n"
"    float halo=exp(-max(d,0.)*14.)*(.08+.25*beat);\n"
"    I+=halo*.7;col=mix(col,vec3(.9,.03,.08),clamp(halo,0.,1.)*.5);\n"
"    const float GAP=.016;\n"
"    bool drawn=false;float lI;vec3 lc;\n"
"    // capa 1: arco, ramas y vena cava (detrás)\n"
"    backVessels(p);\n"
"    if(tD<0.){shadeTube(t,ph,I,col);drawn=true;}\n"
"    // capa 2: el corazón\n"
"    if(d<0.){\n"
"      float dV=gV,dA=gA;\n"
"      vec2 e=vec2(.004,0.);\n"
"      vec2 g=vec2(body(p+e.xy,lub,atr)-body(p-e.xy,lub,atr),body(p+e.yx,lub,atr)-body(p-e.yx,lub,atr))/(2.*e.x);\n"
"      float z=sqrt(clamp(-d/.4,0.,1.));\n"
"      vec3 nr=normalize(vec3(g*.6/max(z,.12),1.));\n"
"      float dif=max(dot(nr,L),0.),spec=pow(max(dot(reflect(-L,nr),vec3(0,0,1)),0.),26.),rim=pow(1.-nr.z,2.);\n"
"      vec2 v=vfr(p);\n"
"      // fibras del miocardio, en espiral alrededor del eje largo\n"
"      float fib=.5+.5*sin((v.x*1.4+v.y*.6)*55.+fbm(v*5.)*5.);\n"
"      // surco coronario (entre aurícula y ventrículo) y descendente anterior\n"
"      float sulc=(1.-smoothstep(.0,.035,abs(dA-dV)))*step(-.25,p.x+.0)*0.+(1.-smoothstep(.0,.03,abs(dA-dV)));\n"
"      float lad=(1.-smoothstep(.01,.028,abs(v.x-(-.04+.06*sin(v.y*2.5+.4)))))*smoothstep(-.62,-.4,v.y)*smoothstep(.6,.45,v.y);\n"
"      // ramas pequeñas: ruido en crestas, solo en ventrículos\n"
"      float rn=abs(fbm(v*vec2(3.,2.2)+vec2(4.1,1.3))-.5);\n"
"      float twig=(1.-smoothstep(.01,.024,rn))*smoothstep(.0,-.1,dV)*.7;\n"
"      float vein=max(max(lad,sulc*.9),twig);\n"
"      float sv=length(p-vec2(-.03,.35));\n"
"      float pulse=smoothstep(.5,1.,sin(sv*24.-t*8.))*(.35+.85*beat);\n"
"      // ola de contracción: de la punta hacia la base\n"
"      float band=exp(-pow((-v.y-mix(.75,-.6,clamp((ph-.02)/.28,0.,1.)))*6.,2.))*step(ph,.34)*smoothstep(.1,-.1,dV);\n"
"      float Ih=.3+.5*dif+.12*fib*z+.55*spec+.3*rim+.3*band+.1*beat;\n"
"      float atrium=smoothstep(.02,-.04,dA-dV); // zona de aurícula: más oscura\n"
"      Ih*=1.-.25*atrium;\n"
"      Ih=mix(Ih,.22+.85*pulse,vein*.75);\n"
"      vec3 hc=mix(vec3(.5,0.,.05),vec3(.95,.05,.09),clamp(dif*1.1,0.,1.));\n"
"      hc=mix(hc,vec3(.6,.02,.2),atrium*.6);\n"
"      hc=mix(hc,vec3(1.,.5,.42),clamp(spec*1.4,0.,1.));\n"
"      hc=mix(hc,vec3(1.,.3,.12),vein*pulse);\n"
"      hc=mix(hc,vec3(.45,0.,.16),vein*(1.-pulse)*.7);\n"
"      float edge=1.-smoothstep(.003,.014,-d);\n"
"      I=mix(Ih,.95,edge*.85);col=mix(hc,vec3(1.,.18,.12),edge*.7);drawn=true;\n"
"    } else if(d<GAP&&drawn) I*=.12;\n"
"    // capa 3: aorta ascendente; capa 4: tronco pulmonar (delante)\n"
"    aortaAsc(p);\n"
"    if(tD<0.){shadeTube(t,ph,I,col);drawn=true;} else if(tD<GAP&&drawn) I*=.12;\n"
"    pulmonary(p);\n"
"    if(tD<0.){shadeTube(t,ph,I,col);} else if(tD<GAP&&drawn) I*=.12;\n"
"  }\n"
"  I=clamp(I,0.,1.);\n"
"  o=vec4(min(col*(.55+.65*I),vec3(1.)),I);\n"
"}\n";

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
	if (!path || FT_Init_FreeType(&ft) || FT_New_Face(ft, path, 0, &face)) { fprintf(stderr, "latido: no puedo abrir la fuente %s\n", path ? path : opt_font); exit(1); }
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

	float R = ho ? ho->h * 0.33f : 470.f;
	float hx = ho ? ho->x + ho->w * 0.5f - 0.1f * R : 0, hy = ho ? ho->y + ho->h * 0.5f + 0.48f * R : 0;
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
static void layer_configure(void *data, struct zwlr_layer_surface_v1 *l, uint32_t serial, uint32_t w, uint32_t h) {
	struct output *o = data;
	zwlr_layer_surface_v1_ack_configure(l, serial);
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
static void layer_closed(void *data, struct zwlr_layer_surface_v1 *l) { running = false; }
static const struct zwlr_layer_surface_v1_listener layer_listener = { layer_configure, layer_closed };

static void output_destroy(struct output *o) {
	if (o->es) { eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ectx); eglDestroySurface(edpy, o->es); }
	if (o->fbo) { glDeleteFramebuffers(1, &o->fbo); glDeleteTextures(1, &o->tex); }
	if (o->ewin) wl_egl_window_destroy(o->ewin);
	if (o->layer) zwlr_layer_surface_v1_destroy(o->layer);
	if (o->surf) wl_surface_destroy(o->surf);
	if (o->xdg) zxdg_output_v1_destroy(o->xdg);
	wl_output_release(o->wl);
	wl_list_remove(&o->link);
	free(o);
}

static void create_surface(struct output *o) {
	o->surf = wl_compositor_create_surface(compositor);
	o->layer = zwlr_layer_shell_v1_get_layer_surface(layer_shell, o->surf, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "latido");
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
static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t f, int32_t fd, uint32_t sz) { close(fd); }
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf, struct wl_array *keys) {}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t s, struct wl_surface *sf) {}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t s, uint32_t t, uint32_t key, uint32_t state) { if (state == WL_KEYBOARD_KEY_STATE_PRESSED) quit(); }
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) {}
static void kb_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) {}
static const struct wl_keyboard_listener kb_listener = { kb_keymap, kb_enter, kb_leave, kb_key, kb_mods, kb_repeat };

static void pt_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y) { wl_pointer_set_cursor(p, s, NULL, 0, 0); }
static void pt_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {}
static void pt_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {}
static void pt_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { if (st == WL_POINTER_BUTTON_STATE_PRESSED) quit(); }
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
static void usage(void) {
	puts("latido [--heart SALIDA] [--fps N] [--bpm N] [--speed PX/S] [--font PATRÓN|RUTA] [--font-size PX] [--timeout S]");
	exit(0);
}

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
		if (!strcmp(a, "-h") || !strcmp(a, "--help")) usage();
		else if (!v) usage();
		else if (!strcmp(a, "--heart")) opt_heart = v;
		else if (!strcmp(a, "--fps")) opt_fps = atof(v);
		else if (!strcmp(a, "--bpm")) opt_bpm = atof(v);
		else if (!strcmp(a, "--speed")) opt_speed = atof(v);
		else if (!strcmp(a, "--font")) opt_font = v;
		else if (!strcmp(a, "--font-size")) opt_font_px = atoi(v);
		else if (!strcmp(a, "--timeout")) opt_timeout = atof(v);
		else usage();
		i++;
	}

	// una sola instancia
	const char *rt = getenv("XDG_RUNTIME_DIR");
	char lockp[512]; snprintf(lockp, sizeof lockp, "%s/latido.lock", rt ? rt : "/tmp");
	int lfd = open(lockp, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB)) return 0;

	t0 = mono();
	wl_list_init(&outputs);
	dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "latido: sin Wayland\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!compositor || !layer_shell) { fprintf(stderr, "latido: el compositor no tiene layer-shell\n"); return 1; }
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
	if (!eglChooseConfig(edpy, cattr, &ecfg, 1, &nc) || nc < 1) { fprintf(stderr, "latido: sin config EGL\n"); return 1; }
	EGLint xattr[] = { EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE };
	ectx = eglCreateContext(edpy, ecfg, EGL_NO_CONTEXT, xattr);
	eglMakeCurrent(edpy, EGL_NO_SURFACE, EGL_NO_SURFACE, ectx);
	prog_scene = link_prog(FS_SCENE);
	prog_glyph = link_prog(FS_GLYPH);
	build_atlas();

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
		struct pollfd pf[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { tfd, POLLIN, 0 } };
		if (poll(pf, 2, -1) < 0 && errno != EINTR) { wl_display_cancel_read(dpy); break; }
		if (pf[0].revents & POLLIN) wl_display_read_events(dpy); else wl_display_cancel_read(dpy);
		if (pf[0].revents & (POLLERR | POLLHUP)) break;
		if (wl_display_dispatch_pending(dpy) < 0) break;
		if (pf[1].revents & POLLIN) {
			uint64_t exp; if (read(tfd, &exp, sizeof exp) < 0) {}
			now_t = mono() - t0;
			if (opt_timeout > 0 && now_t > opt_timeout) break;
			struct output *ho = heart_output();
			wl_list_for_each(o, &outputs, link) render(o, now_t, ho);
		}
	}
	return 0; // el compositor limpia las superficies al cerrar la conexión
}

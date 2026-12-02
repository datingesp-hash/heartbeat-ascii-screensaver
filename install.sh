#!/usr/bin/env bash
# heartbeat-ascii-screensaver installer: builds, installs into ~/.local and hooks it into Hyprland.
#   ./install.sh              install or update
#   ./install.sh --uninstall  remove it (your settings file is kept)
set -euo pipefail
cd "$(dirname "$0")"

PREFIX="${PREFIX:-$HOME/.local}"
NAME=heartbeat-ascii-screensaver
BIN="$PREFIX/bin/$NAME"
SHARE="$PREFIX/share/$NAME"
CONF="${XDG_CONFIG_HOME:-$HOME/.config}/$NAME/$NAME.conf"
HYPR="${XDG_CONFIG_HOME:-$HOME/.config}/hypr"
BEGIN_MARK=">>> $NAME"
END_MARK="<<< $NAME"

say()  { printf '\033[1;31m♥\033[0m %s\n' "$*"; }
fail() { printf '\033[1;31m✗\033[0m %s\n' "$*" >&2; exit 1; }

hypr_file() {
	if [ -f "$HYPR/hyprland.lua" ]; then echo "$HYPR/hyprland.lua"
	elif [ -f "$HYPR/hyprland.conf" ]; then echo "$HYPR/hyprland.conf"
	fi
}

# Quita el bloque de latido (y las líneas sueltas de versiones anteriores al instalador).
strip_block() {
	local f="$1"
	[ -f "$f" ] || return 0
	python3 - "$f" "$BEGIN_MARK" "$END_MARK" <<'EOF'
import sys
f, b, e = sys.argv[1:]
out, skip = [], False
legacy = ('salvapantallas latido', 'El bloqueo con contraseña sigue en SUPER + CTRL + L',
          'Vigilante de latido', '(no salta con música/vídeo', 'Red de seguridad del bloqueo con contraseña de latido',
          'otro bloqueador (latido o hyprlock)', '.local/bin/latido', 'allow_session_lock_restore = true')
lines = open(f).read().split('\n')
for i, l in enumerate(lines):
    if b in l or '>>> latido' in l: skip = True; continue
    if e in l or '<<< latido' in l: skip = False; continue
    if skip: continue
    if any(x in l for x in legacy): continue
    # el unbind de SUPER + L que iba justo antes del bind viejo de latido
    if l.strip() == 'hl.unbind("SUPER + L")' and i + 1 < len(lines) and 'latido' in lines[i + 1]: continue
    out.append(l)
while len(out) > 1 and out[-1] == '' and out[-2] == '': out.pop()
open(f, 'w').write('\n'.join(out))
EOF
}

add_block() {
	local f="$1"
	if [[ "$f" == *.lua ]]; then
		cat >> "$f" <<EOF

-- $BEGIN_MARK (added by install.sh; ./install.sh --uninstall takes it out)
-- Super+L starts the screensaver; the daemon starts it after the idle time in $NAME.conf.
hl.unbind("SUPER + L")
hl.bind("SUPER + L", hl.dsp.exec_cmd("$BIN"))
hl.on("hyprland.start", function() hl.exec_cmd("$BIN --daemon") end)
-- Safety net for require_password: if the screensaver ever died while locked, another locker can take over and unlock.
hl.config({ misc = { allow_session_lock_restore = true } })
-- $END_MARK
EOF
	else
		cat >> "$f" <<EOF

# $BEGIN_MARK (added by install.sh; ./install.sh --uninstall takes it out)
unbind = SUPER, L
bind = SUPER, L, exec, $BIN
exec-once = $BIN --daemon
misc {
    allow_session_lock_restore = true
}
# $END_MARK
EOF
	fi
}

stop_daemon() {
	local p
	# solo el vigilante: el salvapantallas abierto (y un bloqueo) se respetan
	for p in $(pgrep -u "$USER" -f -- "($NAME|latido) --daemon" 2>/dev/null || true); do
		kill "$p" 2>/dev/null || true
		for _ in $(seq 20); do [ -d "/proc/$p" ] || break; sleep 0.1; done # que suelte su candado
	done
}

if [ "${1:-}" = "--uninstall" ]; then
	stop_daemon
	f="$(hypr_file)"; [ -n "$f" ] && { cp "$f" "$f.before-$NAME-uninstall"; strip_block "$f"; }
	rm -f "$BIN"; rm -rf "$SHARE"
	command -v hyprctl >/dev/null && hyprctl reload >/dev/null 2>&1 || true
	say "$NAME removed. Your settings are still in $CONF (delete it if you want)."
	exit 0
fi

# 1) dependencias
need=()
for t in cc make pkg-config wayland-scanner python3; do command -v "$t" >/dev/null || need+=("$t"); done
for m in wayland-client wayland-egl egl glesv2 freetype2 fontconfig libpng xkbcommon; do
	pkg-config --exists "$m" 2>/dev/null || need+=("$m")
done
[ -x /usr/bin/unix_chkpwd ] || [ -x /usr/sbin/unix_chkpwd ] || need+=("unix_chkpwd (pam)")
if [ ${#need[@]} -gt 0 ]; then
	say "Missing: ${need[*]}"
	if command -v pacman >/dev/null; then
		echo "  Install them with:"
		echo "  sudo pacman -S --needed base-devel wayland mesa freetype2 fontconfig libpng libxkbcommon python pam"
	fi
	fail "Install the missing pieces and run ./install.sh again."
fi
[ -n "${WAYLAND_DISPLAY:-}" ] || say "Warning: no Wayland session detected (it is needed to run it, not to install it)."

# 2) compilar e instalar
say "Building…"
make -s
make -s install PREFIX="$PREFIX"
say "Installed $BIN"
if [ -f assets/heart.png ]; then say "Heart image: $SHARE/heart.png"
elif [ ! -f "$SHARE/heart.png" ]; then say "No heart image (assets/heart.png): only the waves will show. See README."; fi

# versión anterior con el nombre "latido": se retira (sus ajustes se importan solos)
if [ -x "$PREFIX/bin/latido" ]; then
	[ -f "$PREFIX/share/latido/heart.png" ] && [ ! -f "$SHARE/heart.png" ] && install -Dm644 "$PREFIX/share/latido/heart.png" "$SHARE/heart.png"
	rm -f "$PREFIX/bin/latido"; rm -rf "$PREFIX/share/latido"
	say "Old 'latido' install replaced (its settings were imported)."
fi

# 3) ajustes (se crea o se pasa al inglés si era antiguo)
"$BIN" --help >/dev/null
say "Settings: $CONF"

# 4) Hyprland
f="$(hypr_file)"
if [ -n "$f" ]; then
	cp "$f" "$f.before-$NAME"
	strip_block "$f"
	add_block "$f"
	say "Hyprland: Super+L and the idle daemon added to $f (backup: $f.before-$NAME)"
	command -v hyprctl >/dev/null && hyprctl reload >/dev/null 2>&1 || true
else
	say "No Hyprland config found: bind \"$BIN\" to a key and run \"$BIN --daemon\" at login."
fi

# 5) vigilante (se relanza con el binario nuevo)
stop_daemon
if [ -n "${WAYLAND_DISPLAY:-}" ]; then
	setsid -f "$BIN" --daemon >/dev/null 2>&1
	say "Idle daemon running."
fi
say "Done. Try it with Super+L (or: $NAME --timeout 10)."

# latido 1.0

An ASCII screensaver for Hyprland (Wayland): an anatomical heart beats on one monitor while
waves of blood spread across every monitor in sync. Blood runs through the coronary vessels.
With `require_password = true` it is a real session lock: the first key tears the heart open and
a red ASCII password field appears in the gap; it unlocks as soon as the password is right.

## Install

    ./install.sh              # install or update
    ./install.sh --uninstall  # remove (keeps your settings file)

The installer checks the dependencies (on Arch it prints the `pacman` line if something is
missing), builds, installs into `~/.local`, creates the settings file, adds Super+L and the idle
daemon to `~/.config/hypr/hyprland.lua` (or `hyprland.conf`) inside a `>>> latido` block (with a
backup of the file) and starts the daemon.

Dependencies: a C compiler, make, pkg-config, wayland-scanner, python3 (build only), wayland,
mesa (EGL + GLES 3), freetype2, fontconfig, libpng, libxkbcommon, pam (`unix_chkpwd`).

## Settings

`~/.config/latido/latido.conf` — plain `key = value`, every option explained inside.
Idle time (`minutes`), what keeps it from starting (media, games, fullscreen, gamepads),
`require_password`, heart monitor, bpm, wave speed, tilt, character size, fps, image.

## Commands

    latido                    show it now (what Super+L does)
    latido --daemon           idle watcher (started with Hyprland)
    latido --timeout 10       closes by itself after 10 s (also unlocks: safe for testing)
    latido --lock / --no-lock force password mode on or off
    LATIDO_DEBUG=1 latido --daemon   explains why it does or doesn't start

## Files

In this folder (source):

| File | What it is |
|---|---|
| `latido.c` | the whole program: Wayland surfaces, session lock, keyboard, password check, idle daemon, settings |
| `shaders/scene.glsl` | the scene: heart, vessels and blood, waves, tear, flesh strands, drops, password field |
| `assets/heart.png` | the heart drawing (red on black) |
| `tools/vessels.py` | the vessel tree, traced by hand over `heart.png` |
| `tools/embed.py` | puts the shader (plus vessels) into the program at build time |
| `protocol/*.xml` | Wayland protocols used (layer-shell, xdg-output, idle-notify, session-lock) |
| `Makefile` | build (`make`) and install (`make install`) |
| `install.sh` | automatic installer / uninstaller |
| `build/` | generated while building (can be deleted) |

Installed:

| File | What it is |
|---|---|
| `~/.local/bin/latido` | the program (one binary, ~100 KB) |
| `~/.local/share/latido/heart.png` | the heart image |
| `~/.config/latido/latido.conf` | your settings |
| `~/.config/hypr/hyprland.lua` | `>>> latido` block: Super+L, daemon at login, lock safety net |
| `$XDG_RUNTIME_DIR/latido.lock`, `latido-daemon.lock` | single-instance locks (temporary) |

## How it works

Two GPU passes: the scene is computed once per character cell (a small texture), then each pixel
only copies its glyph from a font atlas sorted by ink density. ~0.6 % of one CPU core.
The waves use global coordinates, so they cross monitors in sync. The character grid and the
heart drift slowly so no pixel stays lit on an OLED.

Passwords are checked with `unix_chkpwd` (the PAM helper, ~15 ms) in a separate thread on every
key, so no Enter is needed; it does not count towards `pam_faillock`.

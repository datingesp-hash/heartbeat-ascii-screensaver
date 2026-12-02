# heartbeat-ascii-screensaver

A lightweight ASCII screensaver and lock screen for Hyprland (Wayland).

An anatomical heart beats on your main monitor, with blood flowing through its vessels. On every
beat, waves of blood spread out across all your monitors in sync. Everything is drawn in red ASCII
characters on black, and every pixel keeps changing, which is kind to OLED screens.

- Starts after a set idle time, but not while media is playing, a game is running or a window is
  fullscreen.
- Any key or click closes it.
- Optional password lock: the first key tears the heart in half, and a red ASCII password field
  appears in the gap. It unlocks as soon as the password is right, without pressing Enter.
- Optional clock in any corner of the heart monitor (12 or 24 h): tall, rounded digits that light
  up when a wave passes, with blood drops that form, fall and splash into puddles at the bottom.
- Fast and light: about 0.6 % of one CPU core, drawn on the GPU.

## Video

[![heartbeat-ascii-screensaver demo](assets/demo.gif)](https://github.com/datingesp-hash/heartbeat-ascii-screensaver/releases/download/v1.2.2/heartbeat-ascii-screensaver-demo.mp4)

[Watch the full video (28 s, 1440p, 60 fps)](https://github.com/datingesp-hash/heartbeat-ascii-screensaver/releases/download/v1.2.2/heartbeat-ascii-screensaver-demo.mp4).
It shows the clock dripping blood, then the password lock: the first key tears the heart open and
the clock melts away; Escape closes it again and the clock fills back up. Typing is simulated in the recording.

## Install

You need Hyprland, plus these packages on Arch:

    sudo pacman -S --needed base-devel wayland mesa freetype2 fontconfig libpng libxkbcommon python pam

Then:

    git clone https://github.com/datingesp-hash/heartbeat-ascii-screensaver
    cd heartbeat-ascii-screensaver
    ./install.sh

That's it. Press **Super+L** to see it. It also starts by itself after 20 minutes idle.

The installer:
- builds the program and puts it in `~/.local/bin`;
- creates the settings file;
- adds Super+L and the idle watcher to your Hyprland config, inside a marked block, after backing
  up the file.

Run `./install.sh` again to update, or `./install.sh --uninstall` to remove it. Uninstalling keeps
your settings.

### The heart image

The heart is drawn from `assets/heart.png`, a red drawing on black. To use another picture, set
`image = /path/to/heart.png` in the settings. The blood vessels are traced by hand for the bundled
drawing, so set `vessels = false` if you change it.

## Settings

Edit `~/.config/heartbeat-ascii-screensaver/heartbeat-ascii-screensaver.conf`. Every option is
explained inside the file. Changes apply the next time the screensaver starts.

| Option | What it does |
|---|---|
| `minutes` | idle time before it starts (0 = only with Super+L) |
| `respect_media`, `respect_games`, `respect_fullscreen` | don't start while media is playing, a game is running or a window is fullscreen |
| `watch_gamepads` | gamepad use counts as activity |
| `games`, `not_games` | extra programs that count as games, or that don't |
| `require_password` | `true` turns it into a lock screen that needs your user password |
| `heart_monitor` | the monitor the heart beats on (see `hyprctl monitors`) |
| `bpm`, `wave_speed`, `tilt`, `font_size`, `fps` | how it looks |
| `clock`, `clock_size`, `clock_corner`, `clock_format` | the clock: on/off, height in % of the monitor, corner (`top-left`, `top-right`, `bottom-left`, `bottom-right`), `24` or `12` hours |
| `image`, `vessels` | heart picture and its blood vessels |

## Commands

    heartbeat-ascii-screensaver               show it now
    heartbeat-ascii-screensaver --timeout 10  close by itself after 10 s; it also unlocks, so it's safe for testing
    heartbeat-ascii-screensaver --daemon      the idle watcher (started with Hyprland)
    HEARTBEAT_DEBUG=1 heartbeat-ascii-screensaver --daemon   shows why it starts or doesn't

## How it works

The whole program is one C file, plus one shader. It uses these Wayland protocols:
- layer-shell for the screensaver;
- ext-session-lock for the real lock;
- ext-idle-notify to detect idle time;
- xdg-output so the waves line up across monitors.

The scene is computed once per character cell, then each pixel copies its glyph from a font atlas
sorted by ink density. The character grid and the heart drift slowly so no pixel stays lit.

Passwords are checked on every key with `unix_chkpwd`, the standard PAM helper, in a separate
thread.

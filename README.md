# Lunduke Video Player

Lunduke Video Player is a simple, light, fast video player for LCOS, the Lunduke Computer Operating System.

LCOS is Devuan excalibur / Debian 13 with the XFCE desktop on the XLibre X server. Lunduke Video Player is the player that lets LCOS drop Qt: it is GTK 3 and libmpv, and it does not link Qt.

The window is a normal title bar plus the video. Playback controls fade in over the picture and hide again while it is playing. Video is drawn by libmpv's OpenGL render API into a `Gtk::GLArea`, with the X11 `Display` passed through so VA-API can use the same screen as XLibre.

License: GPL-3.0-or-later, because Debian's libmpv is GPL.

## Build

```sh
sudo apt install meson ninja-build g++ pkg-config \
  libgtkmm-3.0-dev libmpv-dev libepoxy-dev libx11-dev
# If `c++` is clang and libstdc++ is not on its link line, use g++.
CXX=g++ meson setup build --prefix=/usr
meson compile -C build
meson test -C build
```

## Run

```sh
./build/lunduke-video
./build/lunduke-video /path/to/video.mp4
./build/lunduke-video a.mp4 b.mkv https://example.com/c.webm
./build/lunduke-video --help
./build/lunduke-video --version
```

Drop files on the window, or use Open. More than one file is a playlist: the first plays and the rest wait. Paths, file:// URIs, and http(s) URLs are accepted. `--` ends options.

`LUNDUKE_VIDEO_DEBUG=1` prints playback state, overlay visibility, fullscreen, and the first non-black frame sample on stderr. It also leaves mpv's own hardware-decoder probe messages visible. A normal run asks mpv for errors only. Driver libraries (libcuda, VDPAU, ALSA, JACK) can still print their own lines; stderr is not redirected.

## Video effects

Right-click the picture and open **Video Effect**. The default is **None**. The effect is drawn by mpv on the video only, including in fullscreen. The control bar, menus, and seek bar stay sharp because they are GTK widgets on top of the picture.

- **None** — the picture as decoded.
- **CRT (Black and White TV)** — a vintage monochrome tube. Grayscale with a warm phosphor tint, scanlines, mild barrel curvature, a vignette, rounded dark corners, a soft glow, and light flicker and grain.
- **CRT (Color TV)** — a consumer color tube. Scanlines, a shadow mask, mild curvature and vignette, a little glow, and a slight softness.
- **CRT (Color TV VHS)** — the color tube plus a tape. Chroma smear and bleed, lower color resolution, a slight tracking wobble, tape noise, and an occasional head-switch band along the bottom.

```sh
./build/lunduke-video --effect bw clip.mp4
./build/lunduke-video --effect color clip.mp4
./build/lunduke-video --effect vhs clip.mp4
./build/lunduke-video --effect none clip.mp4
```

`--effect` is `none`, `bw`, `color`, or `vhs`. It is remembered, same as the menu, after the shader has drawn a frame and no compile error followed that draw. A missing or broken shader is not written. If a write races the error, the previous file is put back. The file is `$XDG_DATA_HOME/lunduke-video/state` (usually `~/.local/share/lunduke-video/state`), one `effect=` line. Missing means None.

The shaders are mpv user shaders (`//!HOOK OUTPUT`) installed in `/usr/share/lunduke-video/shaders/`. They run at the window's pixel size, so the scanline pitch follows the window, and the GTK scale factor widens that pitch on a high-DPI display. An uninstalled build can point at the source with `LUNDUKE_VIDEO_SHADER_DIR=data/shaders`.

The barrel warp, scanline mix, grey weights, and flicker follow Lunduke Terminal's CRT formulas (GPL-3.0-or-later). Bloom is a short handful of samples instead of that terminal's wide blur, so the picture stays watchable.

On llvmpipe and softpipe the player normally sets `gpu-dumb-mode`, which disables user shaders. Choosing an effect turns dumb mode off on the renderer that is already drawing; **None** turns it back on. The GL context is not rebuilt, so the video track stays selected. Bilinear scaling stays, along with the other cheap settings (no dither, no deband, no correct-downscaling, no sigmoid or linear scaling). The intermediate framebuffer stays `rgba8` for None and for every effect. 8-bit video looks the same as mpv's default `rgba16f`. A real GPU keeps `fbo-format=auto`. The shader is the extra CPU, and the cost grows with the window. Flicker, grain, wobble, and the head-switch band use mpv's frame counter, wrapped so it does not lose precision after a few hours. They move only when a frame is drawn. Pausing does not schedule redraws, so a paused picture stays at idle. A shader that fails to load or compile is logged once and the session plays with no effect. That failure is not saved.

libmpv compiles a user shader on the GL thread, inside the first draw that uses it. That draw can hitch once, about 50–200 ms, the first time each effect is shown. Later draws of an effect already compiled in this session do not. Clearing the shader, or turning dumb mode back on, drops that compiled path, so the next switch pays the first-draw cost again. An idle precompile that then restores None does not keep the compile, and the earlier attempt also blocked the GTK thread with synchronous libmpv calls. The player does not compile shaders ahead of the draw that uses them.

Local files use a 48 MiB demuxer cache ahead and 16 MiB back. http and https URLs keep mpv's larger 150 MiB ahead and 50 MiB back.

One llvmpipe measurement with those cheap settings left on (30 fps test pattern, window sized to the video, percent of one core):

| Effect | 360p | 1080p |
| --- | --- | --- |
| None | 41% | 171% |
| CRT (Black and White TV) | 72% | 326% |
| CRT (Color TV) | 77% | 332% |
| CRT (Color TV VHS) | 66% | 331% |

Paused playback was 0% for every effect. None stays in dumb mode, which is why it is cheaper. With the cheap settings kept, a 1080p effect is still about twice None on this software renderer, and the rest of that gap is the shader. A real GPU does the shader on the card. That table was measured before None used `fbo-format=rgba8`. On libmpv 0.40, rgba8 cut 1080p Color from 303% of one core to 265%, with no visible change.

## Package

```sh
packaging/build-deb.sh
```

That writes `packaging/debs/lunduke-video_1.1.0-15_amd64.deb`. Dependencies come from `dpkg-shlibdeps`. `debian/` is a `3.0 (quilt)` source package (`dpkg-buildpackage`, package `lunduke-video`, Debian revision `1.1.0-15`). The program version stays 1.1.0. The upstream tarball is the tree without `debian/`, named `lunduke-video_1.1.0.orig.tar.gz`, and the unpacked directory is `lunduke-video-1.1.0`. `dpkg-buildpackage -us -uc -b` builds just the binary package from this git tree.

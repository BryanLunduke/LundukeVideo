# Lunduke Video

Lunduke Video is a simple, light, fast video player for LCOS, the Lunduke Computer Operating System.

LCOS is Devuan excalibur / Debian 13 with the XFCE desktop on the XLibre X server. Lunduke Video is the player that lets LCOS drop Qt: it is GTK 3 and libmpv, and it does not link Qt.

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
```

Drop a file on the window, or use Open. `lunduke-video FILE` plays that file.

`LUNDUKE_VIDEO_DEBUG=1` prints playback state, overlay visibility, fullscreen, and the first non-black frame sample on stderr.

## Package

```sh
packaging/build-deb.sh
```

That writes `packaging/debs/lunduke-video_0.1.0-1_amd64.deb`. Dependencies come from `dpkg-shlibdeps`. `debian/` is the source-package skeleton (`dpkg-buildpackage`, package `lunduke-video`, version `0.1.0-1`).

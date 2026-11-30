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
./build/lunduke-video a.mp4 b.mkv https://example.com/c.webm
./build/lunduke-video --help
./build/lunduke-video --version
```

Drop files on the window, or use Open. More than one file is a playlist: the first plays and the rest wait. Paths, file:// URIs, and http(s) URLs are accepted. `--` ends options.

`LUNDUKE_VIDEO_DEBUG=1` prints playback state, overlay visibility, fullscreen, and the first non-black frame sample on stderr. It also leaves mpv's own hardware-decoder probe messages visible. A normal run asks mpv for errors only. Driver libraries (libcuda, VDPAU, ALSA, JACK) can still print their own lines; stderr is not redirected.

## Package

```sh
packaging/build-deb.sh
```

That writes `packaging/debs/lunduke-video_1.1.0-4_amd64.deb`. Dependencies come from `dpkg-shlibdeps`. `debian/` is a `3.0 (quilt)` source package (`dpkg-buildpackage`, package `lunduke-video`, Debian revision `1.1.0-4`). The program version stays 1.1.0. The upstream tarball is the tree without `debian/`, named `lunduke-video_1.1.0.orig.tar.gz`, and the unpacked directory is `lunduke-video-1.1.0`. `dpkg-buildpackage -us -uc -b` builds just the binary package from this git tree.

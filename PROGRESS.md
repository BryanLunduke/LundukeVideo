# PROGRESS: rename "Lunduke Video" to "Lunduke Video Player"

Order: editor via Ted, Dec 11, 2026 8:30 PM CT.
Branch: `lunduke-video-player-rename`, off origin/master d8b64c641536ffb738076fc4e74521d4ca311613.
Version: 1.1.0-13 (master is 1.1.0-12; lcos-beta Packages index, Release Date Thu 10 Dec 2026 15:17:30 UTC, has lunduke-video 1.1.0-12).

## Commit 1: rename user-visible strings

- src/main_window.cpp: window title (6 places) and About dialog program name.
- src/application.cpp: Glib::set_application_name.
- data/org.lunduke.LundukeVideo.desktop: Name. There is no GenericName key.
- data/org.lunduke.LundukeVideo.metainfo.xml: <name> and description text.
- data/lunduke-video.1: .TH title and 2 body mentions.
- debian/control and packaging/build-deb.sh: Description.
- README.md: title and 2 mentions; deb file name / revision updated to 1.1.0-13.
- debian/changelog: 1.1.0-13 entry (unstable, same as earlier entries).
- --help / --version print only `lunduke-video` (the binary name); no display name there.
- No gettext / po files in this repo.
- Internal names unchanged: package lunduke-video, binary lunduke-video, app ID org.lunduke.LundukeVideo, .desktop file name, icon name, WM_CLASS, data paths.

## Next

- Build deb with -j2 in a clean env, run tests, screenshot window title on Xvfb :306+.

## Commit 2: build and test results

- Deb: packaging/debs/lunduke-video_1.1.0-13_amd64.deb (gitignored, kept locally)
  SHA256 b0a461dbd00632528afae45f647fc61a5280924fcb64df8613b1e831c46d6898
- Built with packaging/build-deb.sh under `env -i` (no inherited LD_LIBRARY_PATH), DISPLAY=:306 set explicitly, ninja limited to -j2 by a wrapper.
- Build-host gaps worked around without system installs: libmpv-dev, dpkg-dev and fakeroot are not installed on the box, and the old pkg-110 libmpv.so shim now points at a missing /usr/lib/x86_64-linux-gnu/libmpv.so.2. Used a private copy of libmpv.so.2.5.0 (mpv 0.40.0-3+deb13u1) and its missing deps from an unpacked LCOS root, plus private copies of dpkg-dev/fakeroot tools, all under /workspace/lvp-rename/tools.
- Meson tests: 12/12 OK.
- desktop-file-validate: OK. Installed file list identical to the seeded 1.1.0-12 deb.
- Depends identical to 1.1.0-12 except libmpv2 (>= 0.40.0) instead of (>= 0.29); this comes from libmpv2's own shlibs file.
- On Xvfb :306 with xfwm4: window title "Lunduke Video Player" (1.1.0-12 showed "Lunduke Video"); About dialog title "About Lunduke Video Player", name "Lunduke Video Player". WM_CLASS stays "lunduke-video", "lunduke-video".
- --version prints `lunduke-video 1.1.0`; --help starts `Usage: lunduke-video ...` (binary name, unchanged).
- Screenshots: /workspace/lcos-app-reviews/lunduke-video-player-rename/

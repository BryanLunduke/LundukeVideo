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

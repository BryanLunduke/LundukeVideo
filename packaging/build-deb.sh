#!/bin/sh
# Build lunduke-video_<version>_amd64.deb into packaging/debs/ (repo-local).
# The version comes from debian/changelog. The meson build directory is
# temporary and is not the in-repo build/ tree.
#
# Build-Depends for this script (it is not a dpkg-buildpackage source package):
# meson, ninja-build, g++, pkg-config, libgtkmm-3.0-dev, libmpv-dev,
# libepoxy-dev, libx11-dev, plus xvfb and xauth. dpkg-dev supplies
# dpkg-parsechangelog, dpkg-buildflags, and dpkg-shlibdeps.
set -eu

# Match the other LCOS apps: a package build has a display available. If the
# caller did not provide one (including `xvfb-run -a packaging/build-deb.sh`),
# start Xvfb instead of nesting another server.
if [ -z "${DISPLAY:-}" ]; then
  if ! command -v xvfb-run >/dev/null 2>&1; then
    echo "packaging/build-deb.sh: DISPLAY is unset and xvfb-run is not installed (need xvfb and xauth)" >&2
    exit 1
  fi
  exec xvfb-run -a "$0" "$@"
fi

# Some images point c++ at clang. This package is built with g++.
if [ -z "${CXX:-}" ]; then
  if command -v c++ >/dev/null 2>&1 && c++ --version 2>&1 | head -n 1 | grep -qi clang; then
    if command -v g++ >/dev/null 2>&1; then
      export CXX=g++
    fi
  fi
fi

ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

if command -v dpkg-parsechangelog >/dev/null 2>&1; then
  VERSION="$(dpkg-parsechangelog -S Version)"
else
  VERSION="$(sed -n 's/^lunduke-video (\([^)]*\)).*/\1/p' debian/changelog | head -n 1)"
fi
if [ -z "$VERSION" ]; then
  echo "packaging/build-deb.sh: could not read the version from debian/changelog" >&2
  exit 1
fi

PKGNAME="lunduke-video_${VERSION}_amd64"
DEST="$ROOT/packaging/src/lunduke-video"
DEB_DIR="$ROOT/packaging/debs"

# Hardening matches debian/rules (DEB_BUILD_MAINT_OPTIONS=hardening=+all).
# dpkg-buildflags puts -D_FORTIFY_SOURCE in CPPFLAGS and -Wl,-z,now in LDFLAGS
# once bindnow is enabled. Fold CPPFLAGS into the compiler flags so the
# fortified build does not depend on meson reading CPPFLAGS.
export DEB_BUILD_MAINT_OPTIONS="${DEB_BUILD_MAINT_OPTIONS:-hardening=+all}"
if command -v dpkg-buildflags >/dev/null 2>&1; then
  CFLAGS="$(dpkg-buildflags --get CFLAGS)"
  CPPFLAGS="$(dpkg-buildflags --get CPPFLAGS)"
  CXXFLAGS="$(dpkg-buildflags --get CXXFLAGS)"
  LDFLAGS="$(dpkg-buildflags --get LDFLAGS)"
else
  CFLAGS="-g -O2 -fstack-protector-strong -Wformat -Werror=format-security"
  CPPFLAGS="-D_FORTIFY_SOURCE=2"
  CXXFLAGS="-g -O2 -fstack-protector-strong -Wformat -Werror=format-security"
  LDFLAGS="-Wl,-z,relro -Wl,-z,now"
fi
CFLAGS="${CFLAGS} ${CPPFLAGS}"
CXXFLAGS="${CXXFLAGS} ${CPPFLAGS}"
export CFLAGS CXXFLAGS CPPFLAGS LDFLAGS

case "$LDFLAGS" in
  *-Wl,-z,now*) ;;
  *)
    echo "packaging/build-deb.sh: LDFLAGS is missing -Wl,-z,now: $LDFLAGS" >&2
    exit 1
    ;;
esac
case "${CFLAGS} ${CXXFLAGS}" in
  *_FORTIFY_SOURCE*) ;;
  *)
    echo "packaging/build-deb.sh: compiler flags are missing _FORTIFY_SOURCE" >&2
    exit 1
    ;;
esac

# Do not delete $ROOT/build. That directory belongs to a local developer build.
BUILD="$(mktemp -d "${TMPDIR:-/tmp}/lunduke-video-deb.XXXXXX")"
trap 'rm -rf "$BUILD"' EXIT

meson setup "$BUILD" --prefix=/usr --buildtype=release -Dstrip=true
meson compile -C "$BUILD"
meson test -C "$BUILD" --print-errorlogs

rm -rf "$DEST"
meson install -C "$BUILD" --destdir "$DEST"

DOCDIR="$DEST/usr/share/doc/lunduke-video"
mkdir -p "$DOCDIR"
cp "$ROOT/debian/copyright" "$DOCDIR/copyright"
gzip -9n -c "$ROOT/debian/changelog" > "$DOCDIR/changelog.Debian.gz"

MAN1="$DEST/usr/share/man/man1/lunduke-video.1"
if [ -f "$MAN1" ]; then
  gzip -9n "$MAN1"
fi

mkdir -p "$DEST/debian"
cp "$ROOT/debian/control" "$DEST/debian/control"

# dpkg-shlibdeps needs debian/control in cwd.
SHLIBS="$(
  cd "$DEST"
  dpkg-shlibdeps --ignore-missing-info -O \
    -e usr/bin/lunduke-video
)"
# shlibs:Depends=foo, bar
SHLIBS_DEPS="${SHLIBS#shlibs:Depends=}"

# Installed-Size is KiB, counted after docs and the man page are in place.
SIZE="$(du -sk "$DEST/usr" | awk '{print $1}')"

mkdir -p "$DEST/DEBIAN"
cat > "$DEST/DEBIAN/control" << CTRL
Package: lunduke-video
Version: ${VERSION}
Section: video
Priority: optional
Architecture: amd64
Installed-Size: ${SIZE}
Maintainer: LCOS <lcos@lunduke.com>
Homepage: https://lunduke.com
Depends: ${SHLIBS_DEPS}, librsvg2-common, desktop-file-utils, gtk-update-icon-cache
Description: Lunduke Video, a simple GTK 3 video player for LCOS
 Lunduke Video plays video files on the XLibre desktop. It uses GTK 3 and
 libmpv, with no Qt.
CTRL

cat > "$DEST/DEBIAN/postinst" << 'POST'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications >/dev/null 2>&1 || true
  fi
  if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q /usr/share/icons/hicolor >/dev/null 2>&1 || true
  fi
fi
exit 0
POST
chmod 0755 "$DEST/DEBIAN/postinst"

(
  cd "$DEST"
  find usr -type f -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums
)

rm -rf "$DEST/debian"

mkdir -p "$DEB_DIR"
fakeroot dpkg-deb --root-owner-group --build "$DEST" "$DEB_DIR/${PKGNAME}.deb"

echo "built $DEB_DIR/${PKGNAME}.deb"

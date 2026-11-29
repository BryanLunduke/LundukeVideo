#!/bin/sh
# --version must report the meson project version and must not need a display.
set -eu
bin=${1:?missing binary path}
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
expected=$(sed -n "s/^  version: '\\([^']*\\)'.*/\\1/p" "$root/meson.build")
if [ -z "$expected" ]; then
  echo "version: could not read the project version from meson.build" >&2
  exit 1
fi
if [ ! -x "$bin" ]; then
  echo "version: missing $bin" >&2
  exit 1
fi
got=$("$bin" --version)
case "$got" in
  "lunduke-video $expected") ;;
  *)
    echo "version: got '$got' want 'lunduke-video $expected'" >&2
    exit 1
    ;;
esac

#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Put the install page (web/) and the built package together in build/site, as GitHub Pages serves them.
# Run ./build.sh first.
set -e
cd "$(dirname "$0")/.."
OUT=build/site
[ -f build/dinghy.fwsc ] || { echo "make_site.sh: no build/dinghy.fwsc (run ./build.sh first)"; exit 1; }
rm -rf "$OUT"
mkdir -p "$OUT"
cp web/index.html web/fm1pkg.js web/fm1ota.js "$OUT/"
cp build/dinghy.fwsc "$OUT/fm1ump.fwsc"
printf '{"commit": "%s"}\n' "$(git rev-parse HEAD)" > "$OUT/build.json"
echo "site: $OUT"

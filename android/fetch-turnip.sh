#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Gets the graphics driver in the app, Macadamia Turnip: https://github.com/tenapato/macadamia-turnip (its source, patches and changelog).
# Output: android/turnip/turnip-macadamia.zip, checked against the SHA-256 below.
#   TURNIP_ZIP=<file> android/fetch-turnip.sh    takes a driver you built there instead, unchecked
set -euo pipefail
cd -- "$(dirname -- "$0")"
VERSION=1.0.0
SHA256=d5baf4b2738d1e3d5dc1c8fcd21f4fdc0db7763a62ac571ad24a42e831ff1e2f
mkdir -p turnip
if [[ ${TURNIP_ZIP-} ]]; then cp "$TURNIP_ZIP" turnip/turnip-macadamia.zip; echo "using $TURNIP_ZIP"; exit 0; fi
ok() { [[ -f $1 ]] && echo "$SHA256  $1" | shasum -a 256 -c - > /dev/null 2>&1; }
ok turnip/turnip-macadamia.zip && { echo "Macadamia Turnip $VERSION is here already"; exit 0; }
curl -fsSL --retry 3 -o turnip/download.zip "https://github.com/tenapato/macadamia-turnip/releases/download/v$VERSION/macadamia-turnip-$VERSION.zip"
ok turnip/download.zip || { echo "fetch-turnip.sh: the download is not Macadamia Turnip $VERSION" >&2; exit 1; }
mv turnip/download.zip turnip/turnip-macadamia.zip
echo "Macadamia Turnip $VERSION"

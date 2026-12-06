#!/bin/sh
# Draws 3ds/art/banner.png (the HOME Menu banner, 256x128) and banner-3x.png
# from 3ds/art/banner.html with headless Chrome, scaled down with ImageMagick.
#   tools/make_banner.sh
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CHROME=${CHROME:-"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"}
TMP=$(mktemp -d)
"$CHROME" --headless=new --disable-gpu --hide-scrollbars --user-data-dir="$TMP/profile" \
  --window-size=768,384 --screenshot="$TMP/banner-3x.png" "file://$ROOT/3ds/art/banner.html" 2>/dev/null
cp "$TMP/banner-3x.png" "$ROOT/3ds/art/banner-3x.png"
magick "$TMP/banner-3x.png" -filter Lanczos -resize 256x128 "$ROOT/3ds/art/banner.png"
rm -rf "$TMP"
echo "wrote 3ds/art/banner.png and banner-3x.png"

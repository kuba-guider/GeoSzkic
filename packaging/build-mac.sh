#!/bin/bash
# Builds the self-contained app: dist/geoTools.app
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target geoTools
OUT="${1:-dist/geoTools.app}" # optional output path
mkdir -p "$(dirname "$OUT")"
cmake -E rm -rf "$OUT"
ditto build/geoTools.app "$OUT"
macdeployqt "$OUT" -verbose=1
# macdeployqt leaves Homebrew paths inside the libraries. Remove them
# so the app needs nothing outside its own folder
APP="$OUT/Contents"
find "$APP" -type f \( -name '*.dylib' -o -path '*/MacOS/*' -o -path '*.framework/Versions/A/Qt*' \) | while read -r f; do
  [[ "$f" == *.dylib ]] && install_name_tool -id "@executable_path/../Frameworks/$(basename "$f")" "$f" 2>/dev/null
  otool -L "$f" | awk 'NR>1 && ($1 ~ /^\/opt\/homebrew/ || $1 ~ /^@rpath\/lib/) {print $1}' | while read -r dep; do
    install_name_tool -change "$dep" "@executable_path/../Frameworks/$(basename "$dep")" "$f" 2>/dev/null
  done
  otool -l "$f" | awk '/LC_RPATH/{r=1} r&&/ path /{print $2; r=0}' | sort -u | while read -r rp; do
    [[ "$rp" == /opt/homebrew* || "$rp" == @loader_path/../../../* ]] && install_name_tool -delete_rpath "$rp" "$f" 2>/dev/null || true
  done
done
install_name_tool -add_rpath "@executable_path/../Frameworks" "$APP/MacOS/geoTools"
mkdir -p "$APP/Resources"
cp packaging/THIRD_PARTY.txt "$APP/Resources/"
codesign --force --deep --sign - "$OUT"
codesign --verify --deep --strict "$OUT"
echo "Done: $OUT"

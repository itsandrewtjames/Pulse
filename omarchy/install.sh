#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
prefix=${PREFIX:-"$HOME/.local"}
share="$prefix/share/omakey"
export BLOOD_CC="$PWD/scripts/cc-linux.sh" BLOOD_NO_RELR=1
blood pkg fetch
blood build --release --opt s
npm ci --prefix omarchy --ignore-scripts --no-audit --no-fund
install -d "$share" "$prefix/bin" "$prefix/share/applications" "$prefix/share/icons/hicolor/scalable/apps"
scripts/make-recipe.sh "$share/recipe"
python3 scripts/texts.py pack "$share/languages"
install -m644 omarchy/{index.html,chat.css,chat.js,chat.py} omarchy/node_modules/{marked/lib/marked.umd.js,dompurify/dist/purify.min.js} "$share"
install -m644 omarchy/node_modules/marked/LICENSE "$share/marked-license.txt"
install -m644 omarchy/node_modules/dompurify/LICENSE "$share/dompurify-license.txt"
install -m644 LICENSE THIRD_PARTY.md "$share"
cp -r licenses "$share/"
install -m644 omarchy/omakey.svg "$prefix/share/icons/hicolor/scalable/apps/"
install -m755 bloodcast "$prefix/bin/omakey.new"
mv "$prefix/bin/omakey.new" "$prefix/bin/omakey"
for mode in launcher chat; do
    name=Omakey; file=omakey; args=''
    if [[ $mode == chat ]]; then name='Omakey Quick Chat'; file=omakey-chat; args=' chat'; fi
    cat > "$prefix/share/applications/$file.desktop" <<DESKTOP
[Desktop Entry]
Name=$name
Type=Application
Exec="$prefix/bin/omakey"$args
Icon=omakey
Categories=Utility;
Terminal=false
DESKTOP
done

#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
prefix=${PREFIX:-"$HOME/.local"}
share="$prefix/share/pulse"
export BLOOD_CC="$PWD/scripts/cc-linux.sh" BLOOD_NO_RELR=1
blood pkg fetch
blood build --release --opt s
npm ci --omit=dev --prefix omarchy --ignore-scripts --no-audit --no-fund
install -d "$share" "$prefix/bin" "$prefix/share/applications" "$prefix/share/icons/hicolor/scalable/apps"
scripts/make-recipe.sh "$share/recipe"
python3 scripts/texts.py pack "$share/languages"
install -m644 omarchy/{focus.js,keys.html,keys.js,keys.css,index.html,chat.css,chat.js,preferences.js,chat.py,providers.py,pulse_context.py,workspace.py,suite.py,suite.html,suite.css,suite.js,desktop_tools.py,flow_tools.py,developer_tools.py,ai_tools.py,productivity.py,research_tools.py} omarchy/node_modules/{marked/lib/marked.umd.js,dompurify/dist/purify.min.js} "$share"
install -m644 omarchy/node_modules/marked/LICENSE "$share/marked-license.txt"
install -m644 omarchy/node_modules/dompurify/LICENSE "$share/dompurify-license.txt"
install -m644 LICENSE THIRD_PARTY.md "$share"
cp -r licenses "$share/"
install -m644 omarchy/pulse.svg "$prefix/share/icons/hicolor/scalable/apps/"
install -m755 omarchy/pulse-tools "$prefix/bin/pulse-tools"
install -m755 bloodcast "$prefix/bin/pulse.new"
mv "$prefix/bin/pulse.new" "$prefix/bin/pulse"
for mode in launcher chat keys; do
    name=Pulse; file=pulse; args=''
    if [[ $mode == chat ]]; then name='Pulse Quick Chat'; file=pulse-chat; args=' chat'; fi
    if [[ $mode == keys ]]; then name="Pulse Keybindings"; file=pulse-keys; args=" keys"; fi
    cat > "$prefix/share/applications/$file.desktop" <<DESKTOP
[Desktop Entry]
Name=$name
Type=Application
Exec="$prefix/bin/pulse"$args
Icon=pulse
Categories=Utility;
Terminal=false
DESKTOP
done

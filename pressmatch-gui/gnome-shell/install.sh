#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mre31
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
UUID="pressmatch-overlay@local"
DEST="$HOME/.local/share/gnome-shell/extensions/$UUID"
APP_DIR="$HOME/.local/share/applications"

mkdir -p "$(dirname "$DEST")" "$APP_DIR"
rm -rf "$DEST"
cp -a "$HERE/$UUID" "$DEST"
chmod +x "$DEST/position-tool.py"

cat > "$APP_DIR/org.pressmatch.OverlayPosition.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=PressMatch Overlay Position
Comment=Adjust position and size of the fingerprint overlay window
Exec=/usr/bin/python3 $DEST/position-tool.py
Icon=auth-fingerprint-symbolic
Categories=Settings;
EOF

if command -v gnome-extensions >/dev/null 2>&1; then
    gnome-extensions enable "$UUID" || true
fi

echo "Installed $UUID to $DEST."
echo "Log out and log back in once so GNOME Shell loads the extension."
echo "Launch 'PressMatch Overlay Position' to align the window above your physical sensor."

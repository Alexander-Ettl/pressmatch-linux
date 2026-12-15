#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 mre31
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail

UUID="pressmatch-overlay@local"
if command -v gnome-extensions >/dev/null 2>&1; then
    gnome-extensions disable "$UUID" || true
fi

rm -rf "$HOME/.local/share/gnome-shell/extensions/$UUID"
rm -f "$HOME/.local/share/applications/org.pressmatch.OverlayPosition.desktop"

echo "Removed $UUID. Log out and back in if it was still active in the current session."

# Optional GNOME Shell 51 OLED Fingerprint Overlay

Because GNOME Shell (Mutter) does not implement `wlr-layer-shell`, the C11 `hud-c/` overlay and KDE Plasma 6 QML lockscreen widget cannot run on GNOME. This optional GNOME Shell extension provides a native Mutter/Clutter counterpart for **GNOME Shell 51**.

## Features
- **Works everywhere `fprintd` requests a touch:** lock screen (`unlock-dialog`), Polkit authentication dialogs, terminal `sudo`, `fprintd-verify`, and enrollment (`EnrollStatus`).
- **Instant lock-screen appearance:** starts rising on the same frame as the password prompt (and reacts immediately to `VerifyFingerSelected` / `finger-needed`), bypassing GNOME's 500 ms `FINGERPRINT_READY_TIMEOUT_MS` delay.
- **OLED-friendly visual design:** pure `#000000` window with concave bottom-edge fillets rising seamlessly from the bottom bezel, custom `Clutter.ShaderEffect` center-outward ridge reveal, accent-colored touch wave, bright match flash, red shake on mismatch, and silent retract on cancel (`Ctrl+C` / Escape / password unlock).
- **Non-intrusive layering:** passively subscribes to `net.reactivated.Fprint.Device` on the system bus without waking `fprintd`; all actors are `reactive: false` (never blocks clicks or keyboard input); Polkit modal dialogs remain crisp while idle and dim gently on touch.
- **Interactive GTK4 placement tool (`position-tool.py`):** drag, nudge with arrow keys, and scroll/`+`/`-` to align the window directly above any laptop's physical power-button sensor. Saved to `~/.config/pressmatch-overlay/placement.json` and reloaded on every open.
- **Synthetic artwork:** renders a synthetic SVG icon (`print.svg` → `print.png` via `generate-texture.py`), never touching real biometric data.

## Install
```bash
./install.sh
```
Log out and log back in once so GNOME Shell loads the extension.

## Uninstall
```bash
./uninstall.sh
```

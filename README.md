<p align="center">
  <img src="docs/assets/hero-banner.png" alt="PressMatch v4.1 — High-Accuracy Open-Source Linux Fingerprint Stack" width="100%" />
</p>

<p align="center">
  <img src="https://img.shields.io/badge/PressMatch-v4.1-059669?style=for-the-badge&logo=linux&logoColor=white" alt="PressMatch v4.1" />
  <img src="https://img.shields.io/badge/Observed%20FA-0%20%2F%20405%2C600%20per%20geom-10B981?style=for-the-badge" alt="0 / 405,600 Observed False Accepts per Geometry" />
  <img src="https://img.shields.io/badge/Live--Scan%20TAR-95.9%25%20(74.4%25%20all%20DBs)-0284C7?style=for-the-badge" alt="95.9% Live-Scan TAR" />
  <img src="https://img.shields.io/badge/Cold%20CPU-4.7%C3%97%E2%80%935.4%C3%97%20Faster-7C3AED?style=for-the-badge" alt="4.7x-5.4x Faster" />
  <img src="https://img.shields.io/badge/Core-100%25%20Pure%20C%20%C2%B7%20Zero%20OpenCV-D97706?style=for-the-badge" alt="100% Pure C" />
  <img src="https://img.shields.io/badge/Desktop-Wayland%20%C2%B7%20KDE%20Plasma%206%20%C2%B7%20PAM-0EA5E9?style=for-the-badge" alt="Wayland & KDE Plasma 6" />
</p>

<p align="center">
  <b>High-accuracy pure-C open-source fingerprint matching for small-area capacitive Linux sensors</b> — uniting RootSIFT, 2D Pose-Graph Mosaic Stitching, Elastic ZNCC Verification, One-Touch Power-On SSO, Simultaneous Dual-Reader PAM, parallel <code>sudo-rs</code>, and a native C11 Wayland OLED G3 corner HUD.
</p>

---

## Automated AI Agent Setup (Portable Skill Included)

Have a Linux laptop or USB reader with a small capacitive sensor? Hand this repository's portable Agent Skill ([`skills/pressmatch-setup/SKILL.md`](skills/pressmatch-setup/SKILL.md)) to **Claude Code, Codex CLI, Antigravity, Cursor, Gemini CLI, or any `SKILL.md`-compatible agent** — it will detect your exact sensor & Linux distro, compile PressMatch v4.1 cleanly from source, adapt to compatible ELAN/FocalTech PIDs if needed, wire PAM safely with password fallback preserved, install the Touch ID HUD & setup wizard, and walk you through enrollment:

```bash
git clone https://github.com/Alexander-Ettl/pressmatch-linux.git
cd pressmatch-linux
```

Then tell your AI coding agent:
> *"Use the `pressmatch-setup` skill in `skills/pressmatch-setup/SKILL.md` to detect my fingerprint reader, build and install PressMatch v4.1 cleanly on my system, wire up PAM and the Touch ID HUD, and verify everything works."*

*(The repo also includes `.agents/skills/pressmatch-setup` for automatic workspace skill discovery.)*

---

> [!IMPORTANT]
> **Why PressMatch v4.1?** Traditional open-source minutiae engines like **NIST NBIS (`mindtct`/`bozorth3`)** and **SourceAFIS** were engineered for large 500 DPI optical scanners and collapse on tiny laptop capacitive pads (**0.0%–0.2% TAR** for stock `libfprint` NBIS on `64×80`, `150×52`, and `96×96` sensors).
>
> For **small-area capacitive sensors on CPU-only Linux devices (`libfprint`)**, PressMatch v4.1 unifies **12 enrolled strips into a single 2D Pose-Graph fingertip mosaic** and verifies ridge geometry with **pixel-domain Elastic ZNCC (`±1 px`)** in **100% pure C** (zero OpenCV, zero ML runtimes, zero proprietary matching blobs).
>
> **Statistical scope & transparency:** PressMatch v4.1 recorded **0 false accepts in 405,600 public-corpus impostor comparisons per tested geometry** (`74.4%` all-11-DB / `95.9%` live-scan subset TAR on `96×96`; `20.6–34.9 ms` median cold single-thread CPU — **`4.7×–5.4×` faster** than upstream `elanpress` v0). Because repeated crop comparisons share source identities and captures, these observations do **not** establish an independent-trial false-acceptance probability below `1 in 50,000`; we use `0.002%` solely as a nominal reference operating point while expanding head-to-head benchmarking against **JIPNet** and **SIGFM**.

---

## Open-Source Landscape Comparison

How PressMatch v4.1 sits relative to existing open-source fingerprint matchers (head-to-head benchmarking against JIPNet and SIGFM on frozen identity-disjoint manifests is in progress):

| Open-Source Engine | Primary Target | Language & Runtime | Matching Architecture | Small-Sensor `96×96` Status | Reported Impostor Check | Cold CPU (12-Strip) | Full Linux Desktop Stack |
|---|---|---|---|---:|---:|---:|---|
| **PressMatch v4.1** *(this repo)* | **Small capacitive (`64×80`, `150×52`, `96×96`)** | **Pure C + AVX2 SIMD (zero OpenCV/ML)** | **RootSIFT + 2D Pose-Graph Mosaic + Elastic ZNCC + Quad-Tier Gate** | **95.9% Live** *(74.4% all-11-DB, project-reported)* | **`0 / 405,600`** per geom *(correlated crops)* | **`20.6–34.9 ms`** | **Drivers + Power-On SSO + Dual PAM + Parallel `sudo-rs` + OLED G3 HUD** |
| **Upstream `elanpress` v0** | Small ELAN press sensors | Pure C (`libfprint`) | Independent-frame Lowe SIFT (`edge=10`) | 94.3% Live *(69.5% all-11-DB, same harness)* | `0 / 101,400` per geom | `100.9–186.9 ms` | Single-reader `libfprint` driver |
| **JIPNet** *(IEEE TIFS 2025)* | Partial fingerprint pairs (`96×96`–`160×160`) | Python + **PyTorch** (CNN/Transformer) | Pairwise neural verification & relative pose alignment | Published pairwise ref. *(head-to-head planned)* | Paper reports `0.1%` FMR | Neural pairwise *(K× per enroll)* | Research inference repo (no `libfprint`/PAM) |
| **Community SIGFM** (`libfprint !530`) | Small capacitive (`96×96`–`108×88`) | C++ + **OpenCV** | Independent-frame SIFT/AKAZE + Lowe ratio + pairwise geometry | Community baseline *(head-to-head planned)* | Community bench | Host OpenCV SIFT | `libfprint` matcher module only |
| **Stock `libfprint` (NBIS)** | Large swipe / optical scanners | Pure C (NIST NBIS) | `mindtct` minutiae + `bozorth3` graph | **0.2%** *(0.0% on ELAN, same harness)* | `0 / 405,600` *(rejects nearly all)* | `1.2–2.5 ms` | Stock `libfprint` + `fprintd` |
| **SourceAFIS / `libAFIS`** | Full-sized 500 DPI optical scanners | Java / .NET *(community C port)* | Global ridge-minutiae constellation graph | Optimized for full prints; limited on tiny patches | Strong on full-finger FVC | Full-print AFIS | Library only (no `libfprint`/PAM) |

---

## Native Touch ID Experience on Linux

<p align="center">
  <img src="docs/assets/ui-showcase.png" alt="PressMatch Dark-Mode Setup Wizard and Native C11 Wayland OLED G3 Corner HUD" width="100%" />
</p>

- **ELAN `04f3:0c6e` One-Touch Power-On & Sleep Wake SSO (`EMSE1000`):** Implements ELAN's hardware pre-captured power-button SRAM protocol (`0x9a 0x10` check, `0x9a 0x18` pull 15,600 B frame, `0x9a 0x14` clear, `SoftwareSSO_On/Off` across `s2idle` sleep) wired into `elanpress.c`, `pressmatch-elan-sso`, and SDDM `sddm-autologin` (strictly gated by `pam_pressmatch_dual.so`, falling back cleanly to the normal login screen on mismatch).
- **FocalTech FT9201 `2808:93a9` Native Full-Frame Driver:** 100% open-source `96×96` full-frame capture and matching — replacing legacy `64×80` Windows-DLL / PE-loader wrappers with **+10.8% all-DB TAR** (`+7.2%` live-scan TAR) and native multi-finger `identify`.
- **Simultaneous Lid-Aware Dual-Reader PAM (`dual-reader/pam_pressmatch_dual.c`):** Arms built-in ELAN and external FT9201 in parallel on a private per-thread `GMainContext` (eliminating Qt6 / Plasma 6 `kscreenlocker_greet` GLib deadlocks), with automatic lid-closed suppression, instant lid-open auto-rearm via `org.freedesktop.login1` (`LidClosed` / `PrepareForSleep`), `DeviceAdded` hotplug recovery, post-suspend `fprintd` recovery, live press-quality coaching hints (`too_light`, `too_hard`, `off_center`, `moving`, `dry`, `wrong_area`), and intact password fallback everywhere.
- **Opt-In Parallel Fingerprint + Password `sudo-rs` (`dual-reader/sudo-parallel/`):** Shows the normal terminal password prompt while PressMatch listens simultaneously on both readers — whichever method completes first authenticates and cleanly cancels the other.
- **Native C11 Wayland OLED G3 Corner HUD & Setup Wizard (`pressmatch-gui/`):** Pure C11 + Cairo `wlr-layer-shell` overlay (`hud-c/`, `~2 MB` RSS, `0%` idle CPU, click-through input region, display-off resilient, with automatic PyQt6 fallback `pressmatch_hud.py`) rendering a pure-black `#000000` CAD G3 corner fillet with specular keyline, OLED bloom, animated Touch ID whorl, curved status text, and live press-coaching animations for Polkit & `sudo` — paired with a matching native KDE Plasma 6 QML lockscreen twin (`lockscreen/PressMatchPill.qml`), dark-mode DE/EN PyQt6 Setup Wizard (`app.py`, `widgets.py`), and desktop match chime (`success_chime.py`).

---

## System Architecture

```mermaid
flowchart LR
    subgraph HW["Physical Capacitive Sensors"]
        ELAN["ELAN 04f3:0c6e<br/>150×52 Power-Button + SRAM SSO"]
        FT["FocalTech FT9201 2808:93a9<br/>96×96 Native Full-Frame USB"]
    end

    subgraph CORE["PressMatch v4.1 Engine (Pure C · libfprint)"]
        SIFT["RootSIFT Keypoints<br/>(L1 + sqrt Hellinger)"]
        PG["2D Pose-Graph Mosaic<br/>(12-Strip Spatial Stitching)"]
        ZNCC["Elastic Pixel ZNCC<br/>(±1 px · 4-bit Packed Frames)"]
        GATE["Quad-Tier Decision Gate<br/>(0 / 405k per geom · AVX2 SIMD)"]
        SIFT --> PG --> ZNCC --> GATE
    end

    subgraph AUTH["Simultaneous Dual-Reader Auth"]
        FPRINTD["fprintd System D-Bus"]
        PAM["pam_pressmatch_dual.so<br/>(Lid-Open Auto-Arm · Hotplug · Hints)"]
        SSO["pressmatch-elan-sso<br/>(Boot & s2idle Wake Hook)"]
        FPRINTD --> PAM
        SSO --> PAM
    end

    subgraph UX["Native Linux Desktop UX"]
        LOCK["SDDM · KDE Plasma 6 Lockscreen<br/>(Native QML OLED G3 Corner HUD)"]
        POLKIT["Polkit · Parallel sudo-rs<br/>(C11 Wayland OLED G3 Corner HUD)"]
        GUI["PressMatch Setup Wizard<br/>(Dark Spatial Enrollment · Try Mode · Chime)"]
    end

    ELAN --> SIFT
    ELAN -.-> SSO
    FT --> SIFT
    GATE --> FPRINTD
    PAM --> LOCK
    PAM --> POLKIT
    FPRINTD --> GUI
```

---

## Up-to-Date Scientific Benchmarks

Evaluated across **11 public 500 DPI real human fingerprint corpora** (`206` distinct fingers, `1,648` impressions, `405,600` impostor comparisons per sensor geometry across `33,800` directed finger pairs, `2,472` held-out genuine comparisons per geometry) **plus** an initial **live physical capacitive hardware pilot** (`4` anonymized participants, `8` fingers, `96` genuine touches + `672` physical cross-impostor comparisons per sensor geometry on real ELAN & FT9201 hardware).

### Master Public Corpus Matrix (Nominal `0.002%` / `1 in 50,000` Reference Target)

| Sensor Geometry | Algorithm | TAR (All 11 DBs) | Live-Scan TAR (116 f.) | Observed Impostor FA | Naive i.i.d. 95% UB* | Cold CPU (p50) |
|---|---|---:|---:|---:|---:|---:|
| **FT9201 96×96** *(Native)* | Stock `libfprint` NBIS (`bozorth3`) | `0.2%` | `0.2%` | `0 / 405,600` | `< 1 in 135,393` | `2.5 ms` |
| **FT9201 96×96** *(Native)* | Upstream `elanpress` v0 (Lowe SIFT) | `69.5%` | `94.3%` | `0 / 101,400` | `< 1 in 33,849` | `186.9 ms` |
| **FT9201 96×96** *(Native)* | PressMatch v2 (PoseGraph pairs-only) | `75.1%` | `96.4%` | `1 / 405,600` | `< 1 in 85,786` | `34.2 ms` |
| **FT9201 96×96** *(Native)* | **PressMatch v4.1 (Elastic ZNCC + Quad)** | **`74.4%`** | **`95.9%`** | **`0 / 405,600`** | **`< 1 in 135,393`** | **`34.9 ms` (5.4× faster)** |
| **ELAN 150×52** *(Strip)* | Stock `libfprint` NBIS (`bozorth3`) | `0.0%` | `0.0%` | `0 / 405,600` | `< 1 in 135,393` | `2.0 ms` |
| **ELAN 150×52** *(Strip)* | Upstream `elanpress` v0 (Lowe SIFT) | `61.9%` | `88.1%` | `0 / 101,400` | `< 1 in 33,849` | `141.2 ms` |
| **ELAN 150×52** *(Strip)* | **PressMatch v4.1 (Elastic ZNCC + Quad)** | **`65.7%`** | **`89.6%`** | **`0 / 405,600`** | **`< 1 in 135,393`** | **`29.8 ms` (4.7× faster)** |
| **FT9201 64×80** *(DLL Crop)* | Upstream `elanpress` v0 (Lowe SIFT) | `58.4%` | `85.6%` | `0 / 101,400` | `< 1 in 33,849` | `100.9 ms` |
| **FT9201 64×80** *(DLL Crop)* | **PressMatch v4.1 (Elastic ZNCC + Quad)** | **`63.6%`** | **`88.7%`** | **`0 / 405,600`** | **`< 1 in 135,393`** | **`20.6 ms` (4.9× faster)** |

> [!NOTE]
> **\*Statistical caveat:** The Clopper-Pearson values above assume independent Bernoulli trials and are shown for reference only. Because the `405,600` comparisons per geometry reuse `206` fingers (`33,800` unique directed finger pairs × `12` probe crops; sensitivity check at `N = 33,800` gives `< 1 in 11,283` and pairs still share identities), these results do **not** establish a certified or independent-trial false acceptance probability below `1 in 50,000` or equivalence to Apple Touch ID. See [paper-benchmark/PAPER_BENCHMARK_REPORT.md](paper-benchmark/PAPER_BENCHMARK_REPORT.md) for the full 18-row matrix, multi-finger `identify` scaling, and threats to validity.

### 1. Step-by-Step Algorithmic Evolution
<p align="center">
  <img src="paper-benchmark/figures/fig1_algorithm_evolution.png" alt="Figure 1: Step-by-Step Algorithmic Evolution across 6 Algorithms" width="100%" />
</p>

### 2. Security vs. Convenience DET Curve (`405,600` Impostors)
<p align="center">
  <img src="paper-benchmark/figures/fig2_security_det_curve.png" alt="Figure 2: Security vs Convenience Log-FAR DET Curve" width="100%" />
</p>

### 3. Sensor Geometry Ablation (`64×80` Crop vs. `150×52` Strip vs. `96×96` Native)
<p align="center">
  <img src="paper-benchmark/figures/fig3_sensor_geometry.png" alt="Figure 3: Sensor Geometry Impact Under PressMatch v4.1" width="100%" />
</p>

### 4. Cold-Start CPU Latency & Accuracy Pareto Frontier
<p align="center">
  <img src="paper-benchmark/figures/fig4_speed_pareto.png" alt="Figure 4: Cold-Start CPU Latency and Pareto Frontier" width="100%" />
</p>

### 5. Latest Live Physical Capacitive Hardware Replay (Anonymized Aggregate)
Replaying identical lossless raw capacitive frames captured directly from physical **ELAN `04f3:0c6e`** and **FocalTech FT9201 `2808:93a9`** sensors across **4 anonymized participants** (`8` fingers, `96` genuine flat/shifted/tilted touches + `672` physical cross-impostor trials per sensor geometry = **`2,016` physical impostor trials, `0` false accepts**):
- **PressMatch v4.1 outperforms Upstream v0 by `+16.6%` TAR on FT9201 `96×96` (`63.5%` vs `46.9%`), `+9.4%` on ELAN `150×52` (`47.9%` vs `38.5%`), and `+17.7%` on FT9201 `64×80` (`50.0%` vs `32.3%`)** — while stock `libfprint` NBIS scores **`0.0%` (`0/288`)**.

<p align="center">
  <img src="paper-benchmark/figures/fig5_live_hardware_replay.png" alt="Figure 5: Live Physical Capacitive Hardware Replay across 6 Algorithms" width="100%" />
</p>

---

## Repository Structure

| Path | Description |
|---|---|
| [`release-v4.1/`](release-v4.1/) | PressMatch v4.1 `libfprint` drivers (`elanpress*`, `ft9201/ft9201.c`), udev rule, ASan test harness, and install/rollback scripts |
| [`dual-reader/`](dual-reader/) | `pam_pressmatch_dual.c`, `elan_sso_helper.c`, PAM/SDDM/sleep install & rollback scripts, and opt-in parallel fingerprint + password [`sudo-parallel/`](dual-reader/sudo-parallel/) |
| [`pressmatch-gui/`](pressmatch-gui/) | Native C11 Wayland OLED G3 corner HUD ([`hud-c/`](pressmatch-gui/hud-c/)), Plasma 6 QML lockscreen twin (`lockscreen/PressMatchPill.qml`), dark-mode DE/EN PyQt6 Setup Wizard (`app.py`), PyQt6 HUD fallback (`pressmatch_hud.py`), and match chime (`success_chime.py`) |
| [`paper-benchmark/`](paper-benchmark/) | Multi-algorithm C/Python benchmark harness, 300 DPI chart renderer, aggregate public results, and all 5 publication figures |
| [`dual-guide/`](dual-guide/) | Local-only HTML guided dual-sensor capture & replay studio (strict loopback same-origin CSRF guard) |
| [`skills/pressmatch-setup/`](skills/pressmatch-setup/) | Portable AI Agent Skill (`SKILL.md`, `detect_hardware.sh`, `build_pressmatch.sh`, sensor porting & distro PAM guides) |
| [`docs/assets/`](docs/assets/) | Swiss-editorial hardware banner and authentic Setup Wizard + native C11 OLED G3 corner HUD showcase |

---

## Building From Source

### 1. Dual-Reader PAM Module & ELAN SSO Helper (`dual-reader/`)
```bash
cd dual-reader
gcc -O2 -shared -fPIC -Wall -Wextra pam_pressmatch_dual.c \
    $(pkg-config --cflags --libs gio-2.0) /usr/lib/x86_64-linux-gnu/libpam.so.0 \
    -o pam_pressmatch_dual.so
gcc -O2 -Wall -Wextra elan_sso_helper.c \
    $(pkg-config --cflags --libs libusb-1.0) \
    -o pressmatch-elan-sso
sudo bash install-dual-pam.sh
```

For simultaneous terminal password + fingerprint prompts in `sudo-rs`, see [`dual-reader/sudo-parallel/README.md`](dual-reader/sudo-parallel/README.md).

### 2. PressMatch v4.1 `libfprint` Drivers (`release-v4.1/`)
Copy `release-v4.1/source/libfprint/drivers/elanpress*` and `ft9201/ft9201.c` (plus your locally generated `ft9201_fw.h`) into a `libfprint` source tree, build with Meson/Ninja (`meson setup build && ninja -C build`), and install via `sudo bash release-v4.1/install-v4.1.sh`.

### 3. Setup Wizard, Native C11 OLED G3 HUD & Plasma 6 Lockscreen Overlay (`pressmatch-gui/`)
```bash
bash pressmatch-gui/install-gui.sh
```

The installer builds `pressmatch-gui/hud-c/pressmatch-hud` automatically when `wayland-scanner`, Cairo, and Pango headers are installed (falling back cleanly to `pressmatch_hud.py` otherwise), enables the user-level `pressmatch-hud.service`, and installs the user-local Plasma 6 lockscreen QML twin (`lockscreen/install-lockscreen-hud.sh`, zero root required). Successful matches also play a short chime through the desktop audio session (`paplay` or `pw-play`), including in the setup wizard's live Try Mode.

### 4. Benchmark Tools (`paper-benchmark/`)
```bash
cd paper-benchmark
gcc -O2 -Wall -Wextra raw_capture.c $(pkg-config --cflags --libs libusb-1.0) -o raw_capture -lm
```

---

## Privacy, Security & Licensing

> [!NOTE]
> - **Zero personal or biometric data** is committed to this repository (`profiles/`, raw `.bin`/`.raw8`/`.raw16`/`.u8` captures, and personal logs are strictly gitignored).
> - **FT9201 firmware (`ft9201_fw.h`) is proprietary and excluded**; generate it locally from the vendor firmware package before compiling the FT9201 driver, and do not redistribute binaries built with it.
> - All PAM installers preserve full password fallback (`pam_unix.so`) and create automatic backups with one-command rollback (`dual-reader/rollback-dual-pam.sh`).

PressMatch is licensed under **[GPL-3.0-or-later](LICENSE)** by default, with scoped upstream-compatible licenses documented in [REUSE.toml](REUSE.toml) and [LICENSES/](LICENSES/):

| Scope | License | Notes |
|---|---|---|
| Project default (`pressmatch-gui/`, `hud-c/`, `install-lockscreen-hud.sh`, `dual-guide/`, `paper-benchmark/`, `elan_sso_helper.c`, `skills/`) | `GPL-3.0-or-later` | PyQt6 GUI tools combine with `GPL-3.0-only` PyQt6 at runtime |
| `release-v4.1/source/libfprint/drivers/` & `dual-reader/pam_pressmatch_dual.c` | `LGPL-2.1-or-later` | Preserves upstream `libfprint` / Spanne / OMGrant license and PAM `dlopen()` compatibility |
| `dual-reader/sddm-theme/` | `LGPL-2.0-or-later` | Matches upstream KDE/Kubuntu SDDM theme |
| `dual-reader/sudo-parallel/` | `Apache-2.0 OR MIT` | Matches upstream `sudo-rs` |
| `pressmatch-gui/hud-c/protocols/wlr-layer-shell-unstable-v1.xml` | `HPND-sell-variant` | Third-party protocol XML (`© 2017 Drew DeVault`) |

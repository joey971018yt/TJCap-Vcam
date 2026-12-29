<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap" />
</p>

<h1 align="center">TJCap</h1>

<p align="center">
  <a href="README.md">繁體中文</a> ｜ <b>English</b> ｜ <a href="README_JA.md">日本語</a> ｜ <a href="https://joey971018yt.github.io/TJCap-Vcam/">Official Website</a>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-Vcam?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-Vcam/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <img src="https://img.shields.io/badge/Rust-Core%20(0%20deps)-DEA584?logo=rust" alt="Rust Core (0 external deps)" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Unified wired USB virtual capture card for iOS and Android on Windows 10 / 11 — like <b>scrcpy for iOS + Android</b>, built natively for OBS, Discord, and Zoom.<br/>
  Streams up to 3840p, 60/120fps native-aspect video and 48kHz stereo audio over a standard USB-C or Lightning cable.<br/>
  <sub>No hardware capture card · Single app for iPhone, iPad &amp; Android · No iTunes required · No jailbreak or root · 100% local</sub>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><b>⬇ Download Free v3.2.0</b></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/joey971018yt/TJCap-Vcam"><b>⭐ Star on GitHub</b></a>
  &nbsp;·&nbsp;
  <a href="https://joey971018yt.github.io/TJCap-Vcam/scrcpy-for-ios-windows/">🌐 Official Guide</a>
  &nbsp;·&nbsp;
  <a href="https://twitter.com/intent/tweet?text=TJCap%3A%20Free%20open-source%20wired%20USB%20virtual%20capture%20card%20for%20iOS%20%26%20Android%20on%20Windows%20(OBS%2FDiscord%20ready%2C%20no%20iTunes)!&url=https%3A%2F%2Fjoey971018yt.github.io%2FTJCap-Vcam%2F">📣 Share on X</a>
  &nbsp;·&nbsp;
  <a href="https://www.reddit.com/submit?url=https%3A%2F%2Fjoey971018yt.github.io%2FTJCap-Vcam%2F&title=TJCap%3A%20Free%20open-source%20wired%20USB%20virtual%20capture%20card%20for%20iOS%20%26%20Android%20on%20Windows">Reddit</a>
</p>

---

## Why TJCap? (scrcpy for iOS on Windows & Free Capture Card Alternative)

`scrcpy` is great for Android, but it does not support iPhone or iPad and outputs to a window instead of a native capture device. Meanwhile, hardware HDMI capture cards plus adapters cost $50–$180+ USD, and Wi-Fi mirroring apps introduce jitter, latency, or watermarks. **TJCap** brings **both iOS and Android** into one free, open-source Windows DirectShow virtual capture card:

| Feature | TJCap (v3.2.0) | HDMI Capture Card + Dongles | Wi-Fi Mirroring Apps | scrcpy |
| :--- | :--- | :--- | :--- | :--- |
| Cost / License | **Free & Open Source (Apache-2.0)** | \$50–\$180+ USD | Paid / watermarks | Free (Apache-2.0) |
| iOS (iPhone / iPad) | **Yes (no iTunes required)** | Yes (needs adapter) | Varies by app | No (Android only) |
| Android | **Yes (up to 120fps + AudioGuard)** | Requires DP Alt Mode | Yes (Wi-Fi jitter) | Yes |
| OBS / Discord Device | **DirectShow Video + 48kHz Audio** | UVC / HDMI | Window capture only | Window capture only |
| Resolution & Aspect | **Up to 3840p native (no black bars)** | Usually fixed 16:9 | Often capped at 1080p | Native resolution |
| Transport & Privacy | **Wired USB · 100% Local** | Wired HDMI · Local | Wi-Fi · A/V drift | Wired USB / TCP · Local |

---

## Overview

TJCap merges **TJCap for iOS** and **TJCap for Android** into a single native C++20 + zero-dependency Rust Windows application sharing one DirectShow virtual capture card pair: **`TJCap (Video)`** and **`TJCap (Audio)`** (preserving existing COM CLSIDs so current OBS scenes stay intact).

- **Background Detection, Manual Mode Selection**: Continuously detects connected iOS and Android USB devices and displays a status hint without auto-switching modes — you explicitly pick **iOS (iPhone / iPad)** or **Android**.
- **iOS Wired Capture (No iTunes Required)**: Implements Apple's QuickTime / Valeria (`SubClass 0x2A`) USB transport plus a standalone `usbmux` + `lockdownd` pairing engine backed by Windows CNG (`BCrypt`) certificates. Automatically yields if `Apple Mobile Device Service` is already running.
- **Android Direct Capture + `AudioGuard`**: Bundles ADB + `tjcap-server.jar` (`scrcpy-server v5.0.1` — no phone app needed, up to 120 FPS). On Android 13+, `AudioGuard` keeps game audio and voice chat locked to PC/OBS even when opening your mic in-game (no echo from phone speakers). Includes an optional `TJCap Companion APK` + USB AOA fallback when USB Debugging cannot be enabled.
- **Native Aspect Ratio, `D3D11VA` & Memory-Safe Rust Core**: Preserves portrait/landscape native dimensions without black bars (with optional fixed 16:9 canvases) and decodes via `D3D11VA` GPU acceleration with automatic CPU fallback on TDR resets. Protocol parsers, SSE2 bit-exact BT.709 color conversion, and IPC ring-buffer statistics run in zero-dependency `rust/tjcap_core`.
- **WASAPI Audio Monitoring & Live Monitor**: Defaults to following the Windows default playback device (auto-reconnecting on headphone/Bluetooth switches), alongside a borderless fullscreen monitor (`F11`), RivaTuner-style real-time Frame-Time Graph HUD (`Tab` to toggle, `G` for compact mode — color-coding mobile VFR, USB cable jitter, and PC decode load), and 1:1 PNG screenshot capture (`F12`).

---

## Quick Start & Downloads

Download from [GitHub Releases](https://github.com/joey971018yt/TJCap-Vcam/releases/latest):

1. **Installer (recommended)**: [`TJCap-Setup-v3.2.0.exe`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Setup-v3.2.0.exe) (6.8 MB) — registers DirectShow devices & signed `libusb0` driver automatically.
2. **Portable ZIP**: [`TJCap-Portable-v3.2.0.zip`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Portable-v3.2.0.zip) (7.3 MB) — extract and run `TJCap.exe`.
3. **Android AOA Fallback APK**: [`TJCap-Companion-v1.0.0.apk`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Companion-v1.0.0.apk) (129 KB)

### Verify File Integrity (Windows SmartScreen Notice)

The free open-source community build is not yet signed with a commercial OV/EV code-signing certificate, so Windows SmartScreen may show an "Unknown publisher" prompt on first launch. Verify the SHA-256 hash in PowerShell before clicking **More info → Run anyway**:

```powershell
Get-FileHash .\TJCap-Setup-v3.2.0.exe -Algorithm SHA256
```

| v3.2.0 Release Asset | Official SHA-256 |
| :--- | :--- |
| `TJCap-Setup-v3.2.0.exe` | `3fe48ce2dca238c1359107e9aaecef7316123e981b9f6c6fb95e0b20d6893e71` |
| `TJCap-Portable-v3.2.0.zip` | `6f6dd27cb884e11c789ccce81f778e93e8540d7f2f752fc8039a5f5ecf8c1cb1` |
| `TJCap-Companion-v1.0.0.apk` | `bc9049949a5c3432c8ea5f5dfda93049ddaa956e354cad5ed05e137f25c2c72d` |

### Setup Steps

1. Launch `TJCap` (switch between English and Traditional Chinese anytime via **Language**).
2. Select **iOS (iPhone / iPad)** or **Android** under **Device Mode**.
3. **Connect your device**:
   - **iOS**: Plug in an unlocked iPhone/iPad via USB and tap **Trust** on first connection.
   - **Android (ADB Direct, Recommended)**: Enable **Developer Options → USB Debugging**, connect via USB-C, and tap **Always allow**. No phone app is required. (For no-USB-debugging fallback, pick **Companion APK + AOA** and click **Get APK**.)
4. Choose your resolution cap and audio routing, then click **Start Capture**.
5. **In OBS Studio**:
   - Add a **Video Capture Device** → select `TJCap (Video)` (keep Resolution on *Device Default*).
   - Enable **Use custom audio device** → select `TJCap (Audio)`.

---

## USB Link Speed & Resolution Caps

| Detected Link Speed | Max Selectable Cap | Notes |
| :--- | :--- | :--- |
| USB 3.x (`5 / 10 / 20 Gbps`) | `3840p` | Full native resolution for modern phones and tablets |
| USB 2.0 (`480 Mbps`) | `2560p (2K)` | Lightning and USB-C 2.0 cables (`1920p` recommended for long streams) |
| USB 1.1 (`12 Mbps`) | `1280p (720p)` | Hub bandwidth safeguard |

---

## Build from Source (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## License

Released under the [Apache License 2.0](LICENSE). See [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for bundled third-party components (`adb`, `scrcpy-server`, `libusb-1.0.dll`, and signed `libusb0.sys`).

---

<p align="center">
  Saved yourself from buying a hardware capture card? Consider leaving a <b>⭐ Star</b> or sharing TJCap with fellow creators!<br/>
  <a href="https://github.com/joey971018yt/TJCap-Vcam">GitHub Repo</a> ·
  <a href="https://joey971018yt.github.io/TJCap-Vcam/scrcpy-for-ios-windows/">Official Guide</a> ·
  <a href="https://github.com/joey971018yt/TJCap-Vcam/issues">Report an Issue</a>
</p>

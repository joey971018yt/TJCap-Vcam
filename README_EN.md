<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap" />
</p>

<h1 align="center">TJCap</h1>

<p align="center">
  <a href="README.md">繁體中文</a> ｜ <b>English</b>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-Vcam?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-Vcam/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Unified wired USB virtual capture card for iOS and Android on Windows 10 / 11.<br/>
  Streams up to 3840p, 60/120fps native-aspect video and 48kHz stereo audio over a standard USB-C or Lightning cable into OBS, Discord, and Zoom.<br/>
  <sub>No hardware capture card · Single app for iPhone, iPad & Android · No iTunes required · No jailbreak or root</sub>
</p>

---

## Overview

TJCap merges **TJCap for iOS** and **TJCap for Android** into a single native C++20 Windows application sharing one DirectShow virtual capture card pair: **`TJCap (Video)`** and **`TJCap (Audio)`** (preserving existing COM CLSIDs so current OBS scenes stay intact).

- **Background Detection, Manual Mode Selection**: Continuously detects connected iOS and Android USB devices and displays a status hint without auto-switching modes — you explicitly pick **iOS (iPhone / iPad)** or **Android**.
- **iOS Wired Capture (No iTunes Required)**: Implements Apple's QuickTime / Valeria (`SubClass 0x2A`) USB transport plus a standalone `usbmux` + `lockdownd` pairing engine backed by Windows CNG (`BCrypt`) certificates. Automatically yields if `Apple Mobile Device Service` is already running.
- **Android Zero-Filter Direct Capture**: Uses bundled ADB + `tjcap-server.jar` (no phone app needed, up to 120 FPS, default PC/OBS-only audio with automatic phone speaker muting), plus an optional `TJCap Companion APK` + USB AOA fallback when USB Debugging cannot be enabled.
- **Native Aspect Ratio & Hardware Decode**: Preserves portrait/landscape native dimensions without black bars (with optional fixed 16:9 canvases) and decodes via `D3D11VA` GPU acceleration with automatic CPU fallback on TDR resets.
- **WASAPI Audio Monitoring & Live Monitor**: Defaults to following the Windows default playback device (auto-reconnecting on headphone/Bluetooth switches), alongside a borderless fullscreen monitor (`F11`), RivaTuner-style real-time Frame-Time Graph HUD (`Tab` to toggle, `G` for compact mode — color-coding mobile VFR, USB cable jitter, and PC decode load), and 1:1 PNG screenshot capture (`F12`).

| Feature | TJCap (iOS + Android) | Wi-Fi Mirroring Apps | HDMI Capture Card + Dongles |
| :--- | :--- | :--- | :--- |
| Cost | Free & Open Source (Apache-2.0) | Paid / watermarks | \$50–\$180+ USD |
| Devices | iPhone, iPad & Android | Usually single-platform | Requires separate adapters |
| Transport | Wired USB, 60fps (up to 120fps Android) | Wi-Fi jitter & A/V drift | Wired HDMI, bulky cabling |
| Resolution | Up to 3840p native aspect | Often capped at 1080p | Usually fixed 16:9 |

---

## Quick Start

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

## Build from Source (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## License

Released under the [Apache License 2.0](LICENSE). See [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for bundled third-party components (`adb`, `scrcpy-server`, `libusb-1.0.dll`, and signed `libusb0.sys`).

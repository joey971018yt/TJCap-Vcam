<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap for iOS" />
</p>

<h1 align="center">TJCap for iOS</h1>

<p align="center">
  <a href="README.md">繁體中文</a> ｜ <b>English</b>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-for-iOS?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-for-iOS/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Wired USB virtual capture card for iPhone and iPad on Windows 10 / 11.<br/>
  Streams up to native 2K+ 60fps video and 48kHz stereo audio over a standard USB-C or Lightning cable into OBS, Discord, and Zoom.<br/>
  <sub>No capture card · No iTunes required · No jailbreak · No iOS app</sub>
</p>

---

## Overview

TJCap for iOS implements Apple's wired QuickTime / Valeria (`SubClass 0x2A`) media transport in native C++20 on Windows, exposing your iOS device as standard DirectShow video and audio sources.

- **No iTunes Prerequisite**: Includes a standalone `usbmux` + `lockdownd` pairing engine using Windows CNG (`BCrypt`) X.509v3 certificates. Works on a clean PC without Apple software, and automatically yields if `Apple Mobile Device Service` is already running.
- **Native Aspect Ratio**: Preserves exact iPhone (19.5:9) and iPad (4:3) dimensions in portrait or landscape without black bars, alongside optional fixed 16:9 canvases.
- **Hardware H.264 Decode**: Uses `D3D11VA` GPU decoding (~1.1–1.8 ms latency) with automatic fallback to CPU software decoding if a GPU driver reset (TDR) occurs.
- **DirectShow Video + Audio**: Registers `TJCap for iOS (Video)` and `TJCap for iOS (Audio)` (48kHz stereo LPCM) for OBS Studio, Discord, Zoom, and Streamlabs.
- **USB Port Safety**: Attaches a WHQL-signed `libusb0` UpperFilter only to normal-mode iOS parent nodes (`PID 0x1290–0x12AF`), blocks Zadig driver stacking, and rolls back automatically on HVCI / PnP start errors (`TJCAP-E205`).
- **Live Monitor & Screenshots**: Includes a borderless fullscreen display window (`F11`), telemetry HUD (`Tab`), and 1:1 lossless PNG capture (`F12`, copied to clipboard).

| Feature | TJCap for iOS | Wi-Fi AirPlay Apps | HDMI Capture Card + Dongle |
| :--- | :--- | :--- | :--- |
| Cost | Free & Open Source (Apache-2.0) | Paid / watermarks | \$50–\$180+ USD |
| Transport | Wired USB, 60fps | Wi-Fi jitter & A/V drift | Wired HDMI, extra adapters |
| Resolution | Up to 3840p native aspect | Often capped at 1080p | Usually fixed 16:9 |
| Requirements | Standard USB data cable | Same Wi-Fi network | Digital AV adapter + HDMI cable |

---

## Download

Download the latest build from [GitHub Releases](https://github.com/joey971018yt/TJCap-for-iOS/releases/latest):

1. **Installer (Recommended)**: `TJCap-for-iOS-Setup-v2.2.5.exe`  
   Creates shortcuts and registers the DirectShow filters and signed `libusb0` service.
2. **Portable ZIP**: `TJCap-for-iOS-Portable-v2.2.5.zip`  
   Extract all files to a folder and run `TJCap for iOS.exe`.

---

## Quick Start

1. Launch `TJCap for iOS` (switch between English and Traditional Chinese anytime via the **Language** menu).
2. Connect an unlocked iPhone or iPad via USB.
3. Select a resolution cap and click **Start Capture**. On first connection, tap **Trust** on the iOS prompt and enter your passcode.
4. **In OBS Studio**:
   - Add a **Video Capture Device** → select `TJCap for iOS (Video)` (leave Resolution on *Device Default*).
   - Enable **Use custom audio device** → select `TJCap for iOS (Audio)`.

---

## Build from Source (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## License

Released under the [Apache License 2.0](LICENSE). See [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for dynamically loaded third-party components (`libusb-1.0.dll` and signed `libusb0.sys`).

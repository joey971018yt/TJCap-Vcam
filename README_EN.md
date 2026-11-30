<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap for iOS — Wired 2K+ 60fps USB Virtual Capture Card for Windows" />
</p>

<h1 align="center">TJCap for iOS v2.2.0</h1>

<p align="center">
  <a href="README.md"><b>繁體中文</b></a> ｜ <b>English Documentation</b>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-for-iOS?color=2563eb&label=Latest%20Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-for-iOS/total?color=10b981&label=Downloads&logo=windows" alt="Total Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20%20Native-00599C?logo=cplusplus" alt="C++20 Native" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  <b>Turn Any USB-C / Lightning Cable into a 2K+ 60fps iOS Capture Card for Windows 10 & 11</b><br/>
  No Hardware Capture Box · <b>No iTunes Required</b> · No Jailbreak · No iOS App Needed · D3D11VA Hardware Decode · DirectShow Video + 48kHz Audio for OBS / Discord / Zoom
</p>

---

## 🌟 Why TJCap for iOS?

Streaming iPhone or iPad gameplay and apps on a Windows PC traditionally meant choosing between laggy Wi-Fi AirPlay receivers or expensive HDMI capture cards + dongles. **TJCap for iOS** implements Apple's native wired **QuickTime / Valeria (`SubClass 0x2A`)** media transport directly in pure C++20 on Windows:

| Feature | **TJCap for iOS (Open Source)** | Wi-Fi AirPlay Mirroring Apps | Hardware HDMI Capture Card + Dongle |
| :--- | :--- | :--- | :--- |
| **Cost** | **\$0 Free & Open Source (Apache-2.0)** | Paid subscriptions / watermarks | \$50 – \$180+ USD |
| **Latency & Smoothness** | **⚡ Wired USB · 60fps (~1.6ms GPU decode)** | Wi-Fi jitter, packet loss & A/V drift | Low latency, bulky adapters & heat |
| **Resolution & Aspect** | **💎 Up to Native 2.8K / 3840p (Zero Black Bars)** | Often locked to compressed 1080p | Usually fixed 16:9 (huge iPad pillarboxes) |
| **Prerequisites** | **🔌 Zero! Built-in iTunes-Free Trust Engine** | Same Wi-Fi / Bonjour / firewall rules | Apple Digital AV Adapter + HDMI cable |
| **OBS / Discord Integration** | **🎥 Native DirectShow Video + 48kHz LPCM Audio** | Fragile window-capture workarounds | UVC Capture Device |

---

## ✨ Key Highlights

- **🔌 Built-in iTunes-Free Standalone Trust Engine (`v2.2.0`)**: Includes an embedded `usbmux` (v1/v2) + `lockdownd` pairing engine powered by native Windows CNG (`BCrypt`) X.509v3 certificates. Works out-of-the-box on a clean Windows PC **without installing iTunes or Apple Devices**, while automatically yielding in zero-conflict coexistence mode if Apple's service is already running.
- **💎 True Native Aspect Ratio up to 2.8K / 4K @ 60fps**: Automatically detects USB link speed (`USB 3.x 5–20 Gbps` vs `USB 2.0 480 Mbps`) to unlock optimal resolution ceilings (e.g., iPhone 16 Pro Max `2868×1320`, iPad Pro `2752×2064`) with zero black bars in OBS.
- **⚡ Ultra-Low-Latency `D3D11VA` GPU Decode + Auto-Fallback**: Decodes H.264 in ~1.1ms on GPU and seamlessly falls back to CPU software decode without dropping your live stream if a GPU driver reset (TDR) occurs.
- **🎨 Midnight Dark Studio Console + Fullscreen Live Monitor**: Native Win10/11 dark mode UI with live FPS/Mbps/Latency sparkline telemetry, borderless fullscreen monitor (`F11`), 1:1 lossless 2K+ PNG screenshots (`F12` + auto-clipboard), and instant **English / 繁體中文** switching.
- **🛡️ USB Port Safety & Auto-Rollback Guard**: Non-destructive WHQL `libusb0` UpperFilter attachment with strict normal-mode iOS PID filtering (`0x1290–0x12AF`), Zadig stack-conflict blocking, and automatic PnP/HVCI rollback protection (`TJCAP-E205`).

---

## 📦 Download & Installation

Grab the latest release from **[GitHub Releases](https://github.com/joey971018yt/TJCap-for-iOS/releases/latest)**:

1. **Recommended — Windows Installer (`TJCap-for-iOS-Setup-v2.2.0.exe`)**
   - Creates Desktop & Start Menu shortcuts, registers the `TJCap for iOS (Video)` and `TJCap for iOS (Audio)` DirectShow virtual capture devices, and includes a built-in SHA-256 verified GitHub auto-updater.
2. **No-Install Portable ZIP (`TJCap-for-iOS-Portable-v2.2.0.zip`)**
   - Extract all files to any folder and launch **`TJCap for iOS.exe`**.

---

## 🚀 30-Second Quick Start

1. **Launch `TJCap for iOS`** (automatically adapts to English or Traditional Chinese; switch anytime in the bottom-right **🌐 Language** dropdown).
2. **Connect your iPhone or iPad via USB** and unlock the screen:
   - TJCap automatically detects your USB port & cable speed (`USB 3.2 10Gbps`, `USB 3.0 5Gbps`, or `USB 2.0 480Mbps`) and unlocks the matching resolution ceiling.
3. **Click `🚀 Smart Start`**:
   - On first connection, tap **"Trust"** on your iPhone/iPad's *"Trust This Computer?"* prompt and enter your passcode (remembered permanently).
   - Preview directly inside the console, double-click the preview (or press `F11`) for **TJCap Live Monitor**, or press `F12` for a **1:1 full-resolution lossless PNG screenshot**.
4. **Stream in OBS Studio / Discord / Zoom**:
   - In OBS Studio, add a **Video Capture Device** ➔ select **`TJCap for iOS (Video)`** (leave resolution at *Device Default* for automatic borderless native aspect ratio).
   - Check *Use custom audio device* ➔ select **`TJCap for iOS (Audio)`** for bit-perfect 48kHz stereo digital audio.

---

## 🛠 Building from Source (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## 📄 License

Licensed under the **[Apache License 2.0](LICENSE)**. See [NOTICE](NOTICE) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for details on dynamically loaded third-party components (`libusb-1.0.dll` and signed `libusb0.sys`).

⭐ **If TJCap for iOS saved you from buying a hardware capture card, please consider giving the repository a Star!**

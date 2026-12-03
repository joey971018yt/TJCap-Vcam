<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap for iOS" />
</p>

<h1 align="center">TJCap for iOS</h1>

<p align="center">
  <b>繁體中文</b> ｜ <a href="README_EN.md">English</a>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-for-iOS?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-for-iOS/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Windows 10 / 11 專用的 iPhone / iPad 有線 USB 虛擬擷取卡。<br/>
  透過一般 USB-C 或 Lightning 傳輸線輸出最高 2K+ 60fps 畫面與 48kHz 立體聲音訊，直入 OBS、Discord 與 Zoom。<br/>
  <sub>免實體擷取卡 · 免預裝 iTunes · 免越獄 · 免安裝手機端 App（原名 JCast for iOS）</sub>
</p>

---

## 功能特點

- **有線直連**：實作 Apple QuickTime / Valeria (`SubClass 0x2A`) 媒體協定，避免無線投屏受 Wi-Fi 干擾掉幀或音畫不同步。
- **免裝 iTunes**：內建 `usbmux` + `lockdownd` 配對引擎（Windows 原生 `BCrypt` 簽章），空機插線點選「信任」即可使用；若系統已安裝 iTunes / Apple 裝置則自動退讓共存。
- **原生比例輸出**：保留 iPhone 19.5:9、iPad 4:3 直橫屏原始比例，在 OBS 中無黑邊；另提供固定 16:9 畫布模式。
- **低延遲硬解**：預設使用 `D3D11VA` GPU 硬體解碼（約 1.1–1.8 ms），若遇顯卡驅動重置（TDR）會自動切換為 CPU 軟解，不中斷串流。
- **雙路 DirectShow 裝置**：註冊 `TJCap for iOS (Video)` 與 `TJCap for iOS (Audio)`，相容 OBS Studio、Streamlabs、Discord 等軟體。
- **內建監視器與截圖**：支援獨立無邊框全螢幕視窗（`F11`）、即時數據 HUD（`Tab`）與 1:1 原始解析度 PNG 截圖（`F12`，同步複製至剪貼簿）。

| 項目 | TJCap for iOS | 無線 AirPlay 軟體 | HDMI 擷取卡 + 轉接頭 |
| :--- | :--- | :--- | :--- |
| 成本 | 免費開源 (Apache-2.0) | 多數需付費或有浮水印 | 約 NT\$1,500–5,000+ |
| 傳輸與延遲 | USB 有線 60fps | 受 Wi-Fi 訊號影響 | 低延遲，但須外接轉接頭與線材 |
| 畫面比例 | 最高 3840p 原生比例 | 多數鎖定 1080p | 多數固定 16:9（iPad 有黑邊） |
| 前置需求 | 一條支援傳輸的 USB 線 | 同網段 Wi-Fi | Apple AV 轉接頭 + HDMI 線 |

---

## 下載與安裝

請至 [Releases](https://github.com/joey971018yt/TJCap-for-iOS/releases/latest) 下載最新版本：

1. **安裝版（建議）**：`TJCap-for-iOS-Setup-v2.2.5.exe`  
   自動建立桌面捷徑並註冊 DirectShow 虛擬擷取卡與 WHQL 簽章 `libusb0` 過濾服務。
2. **免安裝便攜版**：`TJCap-for-iOS-Portable-v2.2.5.zip`  
   完整解壓縮後執行 `TJCap for iOS.exe`。

兩種版本皆支援程式內檢查更新與 `SHA-256` 校驗自動升級。

---

## 快速開始

1. 開啟 `TJCap for iOS`，以 USB 線連接解鎖狀態的 iPhone 或 iPad。
2. 確認解析度上限後點擊 **「開始擷取」**（首次連接時，請在手機上點選「信任」並輸入鎖屏密碼）。
3. **單純當外接螢幕**：雙擊右側預覽畫面（或點「獨立視窗」），按 `F11` 切換全螢幕、`F12` 擷取原圖。
4. **連接 OBS Studio**：
   - 新增「視訊擷取裝置」→ 選擇 `TJCap for iOS (Video)`（解析度維持「裝置預設值」）。
   - 勾選底部「使用自訂音訊裝置」→ 選擇 `TJCap for iOS (Audio)`。

---

## USB 速率與解析度上限

程式僅在**開始擷取前**依連接埠與線材速率開放對應選項；開始傳輸後會固定所選解析度，不會在直播途中變動：

| 偵測速率 | 最高可選上限 | 說明 |
| :--- | :--- | :--- |
| USB 3.x (`5 / 10 / 20 Gbps`) | `3840p` | 支援 iPhone Pro Max `2868×1320`、iPad Pro `2752×2064` 等完整原生解析度 |
| USB 2.0 (`480 Mbps`) | `2560p (2K)` | 適用 Lightning 與一般 USB-C 2.0 線材；長時間直播建議選 `1920p` |
| USB 1.1 (`12 Mbps`) | `1280p (720p)` | 低速集線器限流保護 |

---

## 從原始碼建置 (Windows x64 MSVC)

```powershell
cmake -S . -B build-msvc -A x64
cmake --build build-msvc --config Release --parallel
.\build-msvc\Release\ios_vcam_tests.exe
```

---

## 更新紀錄與授權

- 歷次版本改動請見 [CHANGELOG.md](CHANGELOG.md)。
- 原始碼以 [Apache License 2.0](LICENSE) 授權發布；動態載入之第三方元件說明請見 [NOTICE](NOTICE) 與 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

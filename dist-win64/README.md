<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap" />
</p>

<h1 align="center">TJCap</h1>

<p align="center">
  <b>繁體中文</b> ｜ <a href="README_EN.md">English</a>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-Vcam?color=2563eb&label=Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-Vcam/total?color=10b981&label=Downloads&logo=windows" alt="Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus" alt="C++20" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  Windows 10 / 11 專用的 iOS 與 Android 有線 USB 虛擬擷取卡。<br/>
  透過一般 USB-C 或 Lightning 傳輸線輸出最高 3840p、60/120fps 畫面與 48kHz 立體聲音訊，直入 OBS、Discord 與 Zoom。<br/>
  <sub>免實體擷取卡 · 單一程式支援 iPhone / iPad 與 Android · 免預裝 iTunes · 免越獄 / 免 Root（原 TJCap for iOS & TJCap for Android 合併版）</sub>
</p>

---

## 功能特點

- **雙平台整合、共用擷取卡**：合併 iOS 與 Android 擷取核心，統一註冊 `TJCap (Video)` 與 `TJCap (Audio)` DirectShow 虛擬擷取卡（沿用原 COM `CLSID`，舊版 OBS 場景可直接延續使用）。
- **背景偵測、手動選擇模式**：背景自動偵測已連接的 iOS / Android USB 裝置並顯示狀態提示，但不會自動誤切模式，由使用者在介面明確點選 `iOS (iPhone / iPad)` 或 `Android`。
- **iOS 有線直連（免裝 iTunes）**：實作 Apple QuickTime / Valeria (`SubClass 0x2A`) 媒體協定，內建 `usbmux` + `lockdownd` 免 iTunes 信任配對引擎（Windows 原生 `BCrypt` 憑證），若已安裝 iTunes / Apple 裝置則自動共存。
- **Android 零驅動過濾直連**：內建 ADB + `tjcap-server.jar`（免裝手機端 App，最高 120 FPS，預設手機自動靜音、僅電腦與 OBS 發聲）；另附 `TJCap Companion APK` + USB AOA 免開 USB 偵錯備援模式。
- **原生比例輸出與硬體解碼**：保留手機 / 平板原始比例（無黑邊），並提供固定 16:9 畫布；預設以 `D3D11VA` GPU 硬體解碼，顯卡驅動重置（TDR）時自動切換 CPU 軟解。
- **電腦音訊監聽與獨立監視器**：預設跟隨 Windows 預設播放裝置並支援耳機 / 藍牙熱切換重連；內建獨立無邊框全螢幕視窗（`F11`）、即時遙測 HUD（`Tab`）與原圖 PNG 截圖（`F12`，同步寫入剪貼簿）。

| 項目 | TJCap (iOS + Android) | 無線投屏軟體 | HDMI 擷取卡 + 轉接頭 |
| :--- | :--- | :--- | :--- |
| 成本 | 免費開源 (Apache-2.0) | 多數需付費或有浮水印 | 約 NT$1,500–5,000+ |
| 支援裝置 | iPhone / iPad + Android 手機 / 平板 | 依軟體而異 | 須分別購置轉接頭 |
| 傳輸與延遲 | USB 有線 60fps（Android 最高 120fps） | 受 Wi-Fi 訊號影響 | 低延遲，但須外接轉接頭與線材 |
| 畫面比例 | 最高 3840p 原生比例 | 多數鎖定 1080p | 多數固定 16:9（平板常有黑邊） |

---

## 安裝與使用

### 下載

可於 [Releases](https://github.com/joey971018yt/TJCap-Vcam/releases) 取得 Windows x64 安裝版或便攜版（舊版 `TJCap for iOS` 使用者亦可透過程式內更新升級）：

1. **安裝版（建議）**：`TJCap-Setup-v3.0.1.exe`  
   自動註冊 `TJCap (Video)` / `TJCap (Audio)` DirectShow 虛擬擷取卡、安裝 WHQL 簽章 `libusb0` 服務並清理舊版捷徑。
2. **免安裝便攜版**：`TJCap-Portable-v3.0.1.zip`  
   完整解壓縮後執行 `TJCap.exe`。

### 快速開始

1. 開啟 `TJCap`，於介面頂部 **「裝置模式」** 選擇 `iOS (iPhone / iPad)` 或 `Android`。
2. **連接裝置**：
   - **iOS**：以 USB 線連接解鎖的 iPhone / iPad，首次連接點選手機「信任」並輸入密碼。
   - **Android（推薦 ADB 直連）**：手機開啟「開發者選項 → USB 偵錯」，插上 USB-C 線後點選「一律允許」即可，免裝手機 App。若無法開啟 USB 偵錯，可切換至「免 USB 偵錯模式 (Companion APK + AOA)」並點「取得 APK」安裝至手機。
3. 確認解析度上限與音訊輸出後，點擊 **「開始擷取」**。
4. **連接 OBS Studio**：
   - 新增「視訊擷取裝置」→ 選擇 `TJCap (Video)`（解析度/FPS 類型維持「裝置預設值」）。
   - 勾選底部「使用自訂音訊裝置」→ 選擇 `TJCap (Audio)`。
   - 若僅需外接螢幕遊玩或監看，雙擊右側預覽視窗或點「獨立視窗」按 `F11` 即可全螢幕，無須開啟 OBS。

---

## USB 速率與解析度上限

程式僅在**開始擷取前**依連接埠與線材速率開放對應選項；開始傳輸後固定該次解析度，不會在直播途中變動：

| 偵測速率 | 最高可選上限 | 說明 |
| :--- | :--- | :--- |
| USB 3.x (`5 / 10 / 20 Gbps`) | `3840p` | 支援旗艦手機與平板完整原生解析度 |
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
- 原始碼以 [Apache License 2.0](LICENSE) 授權發布；隨附之第三方開源元件說明請見 [NOTICE](NOTICE) 與 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。

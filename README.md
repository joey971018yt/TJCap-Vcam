<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap" />
</p>

<h1 align="center">TJCap</h1>

<p align="center">
  <b>繁體中文</b> ｜ <a href="README_EN.md">English</a> ｜ <a href="README_JA.md">日本語</a> ｜ <a href="https://joey971018yt.github.io/TJCap-Vcam/">Official Website</a>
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
  Windows 10 / 11 專用的 iOS 與 Android 有線 USB 虛擬擷取卡（可作為 iOS 版 <code>scrcpy</code> + Android 高幀率 OBS 替代方案）。<br/>
  透過一般 USB-C 或 Lightning 傳輸線輸出最高 3840p、60/120fps 原生比例畫面與 48kHz 立體聲音訊，直入 OBS、Discord 與 Zoom。<br/>
  <sub>免買實體擷取卡 · 單一程式支援 iPhone / iPad 與 Android · 免預裝 iTunes · 免越獄 / 免 Root · 100% 本機處理（原 TJCap for iOS & TJCap for Android 合併版）</sub>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-Vcam/releases/latest"><b>⬇ 免費下載 v3.2.0</b></a>
  &nbsp;·&nbsp;
  <a href="https://github.com/joey971018yt/TJCap-Vcam"><b>⭐ Star on GitHub</b></a>
  &nbsp;·&nbsp;
  <a href="https://joey971018yt.github.io/TJCap-Vcam/iphone-obs-usb-capture-card/">🌐 繁中實戰指南</a>
  &nbsp;·&nbsp;
  <a href="https://twitter.com/intent/tweet?text=TJCap%20%E2%80%94%20%E5%85%8D%E8%B2%B7%E6%93%B7%E5%8F%96%E5%8D%A1%EF%BC%81iPhone%2FiPad%2FAndroid%20%E4%B8%80%E6%A2%9D%20USB%20%E7%B7%9A%E7%9B%B4%E5%85%A5%20Windows%20OBS%EF%BC%88%E5%85%8D%E8%B2%BB%E9%96%8B%E6%BA%90%E3%80%81%E5%85%8D%20iTunes%EF%BC%89&url=https%3A%2F%2Fjoey971018yt.github.io%2FTJCap-Vcam%2F">📣 分享到 X</a>
  &nbsp;·&nbsp;
  <a href="https://www.reddit.com/submit?url=https%3A%2F%2Fjoey971018yt.github.io%2FTJCap-Vcam%2F&title=TJCap%3A%20Free%20open-source%20wired%20USB%20virtual%20capture%20card%20for%20iOS%20%26%20Android%20on%20Windows">Reddit</a>
</p>

---

開發接手請先閱讀 [HANDOFF.md](HANDOFF.md)，內含擷取修復、打包差異及實機驗收清單。

## 為什麼選擇 TJCap？（免買硬體擷取卡 / iOS 版 scrcpy）

許多想在 Windows 實況手遊或 iPad 繪圖的創作者，不是被迫花 NT$1,500–5,000+ 購買 HDMI 擷取卡與轉接頭，就是忍受無線投屏的 Wi-Fi 抖動與浮水印。`scrcpy` 在 Android 上非常好用，但不支援 iPhone / iPad，且需額外用視窗擷取。**TJCap** 在單一免費開源程式中同時解決這兩個痛點：

| 項目 | TJCap (v3.2.0) | HDMI 擷取卡 + 轉接頭 | 無線投屏軟體 | scrcpy |
| :--- | :--- | :--- | :--- | :--- |
| 成本 / 授權 | **免費開源 (Apache-2.0)** | 約 NT$1,500–5,000+ | 多數需付費或有浮水印 | 免費開源 (Apache-2.0) |
| iOS (iPhone / iPad) | **支援（免裝 iTunes）** | 支援（須另購轉接頭） | 依軟體而異 | 不支援（僅 Android） |
| Android | **支援（最高 120fps + AudioGuard）** | 須支援 DP Alt Mode | 支援（易受 Wi-Fi 影響） | 支援 |
| OBS 原生虛擬裝置 | **DirectShow 視訊 + 48kHz 音訊** | UVC / HDMI 視訊 + 音訊 | 多僅能視窗擷取 | 需視窗擷取 |
| 畫面比例與上限 | **最高 3840p 原生比例（無黑邊）** | 多數固定 16:9（平板常有黑邊） | 多數鎖定 1080p | 原生比例 |
| 傳輸與隱私 | **USB 有線 · 100% 本機零上傳** | HDMI 有線 · 本機 | Wi-Fi · 音畫易不同步 | USB / TCP · 本機 |

---

## 功能特點

- **雙平台整合、共用擷取卡**：合併 iOS 與 Android 擷取核心，統一註冊 `TJCap (Video)` 與 `TJCap (Audio)` DirectShow 虛擬擷取卡（沿用原 COM `CLSID`，舊版 OBS 場景可直接延續使用）。
- **背景偵測、手動選擇模式**：背景自動偵測已連接的 iOS / Android USB 裝置並顯示狀態提示，但不會自動誤切模式，由使用者在介面明確點選 `iOS (iPhone / iPad)` 或 `Android`。
- **iOS 有線直連（免裝 iTunes）**：實作 Apple QuickTime / Valeria (`SubClass 0x2A`) 媒體協定，內建 `usbmux` + `lockdownd` 免 iTunes 信任配對引擎（Windows 原生 `BCrypt` 憑證），若已安裝 iTunes / Apple 裝置則自動共存。
- **Android 零驅動過濾直連 + `AudioGuard`**：內建 ADB + `tjcap-server.jar`（`scrcpy-server v5.0.1`，免裝手機端 App，最高 120 FPS）；Android 13+ 支援 `AudioGuard` 動態路由鎖定，手遊開麥語音時仍維持聲音送往電腦／OBS、手機喇叭不回音。另附 `TJCap Companion APK` + USB AOA 免開 USB 偵錯備援模式。
- **原生比例輸出與記憶體安全 Rust 核心**：保留手機 / 平板原始比例（無黑邊），並提供固定 16:9 畫布；預設以 `D3D11VA` GPU 硬體解碼（TDR 時自動切換 CPU 軟解），關鍵協定解析、SSE2 BT.709 色彩轉換與共享環形緩衝已移轉至零外部依賴 `rust/tjcap_core`。
- **電腦音訊監聽與獨立監視器**：預設跟隨 Windows 預設播放裝置並支援耳機 / 藍牙熱切換重連；內建獨立無邊框全螢幕視窗（`F11`）、RivaTuner 風格即時影格時間折線圖 HUD（`Tab` 切換、`G` 精簡模式，一眼分辨手機端 VFR / USB 線材抖動 / PC 解碼負載）與原圖 PNG 截圖（`F12`，同步寫入剪貼簿）。

---

## 安裝與使用

### 下載

可於 [GitHub Releases](https://github.com/joey971018yt/TJCap-Vcam/releases/latest) 取得 Windows x64 安裝版或便攜版（舊版 `TJCap for iOS` 使用者亦可透過程式內更新升級）：

1. **安裝版（建議）**：[`TJCap-Setup-v3.2.0.exe`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Setup-v3.2.0.exe)（6.8 MB）  
   自動註冊 `TJCap (Video)` / `TJCap (Audio)` DirectShow 虛擬擷取卡、安裝 WHQL 簽章 `libusb0` 服務並清理舊版捷徑。
2. **免安裝便攜版**：[`TJCap-Portable-v3.2.0.zip`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Portable-v3.2.0.zip)（7.3 MB）  
   完整解壓縮後執行 `TJCap.exe`。
3. **Android 免偵錯備援 APK**：[`TJCap-Companion-v1.0.0.apk`](https://github.com/joey971018yt/TJCap-Vcam/releases/download/v3.2.0/TJCap-Companion-v1.0.0.apk)（129 KB）

### Windows SmartScreen 提醒與 SHA-256 校驗碼

免費開源版本目前尚未購置商業 OV/EV 程式碼簽章憑證，首次執行跳出 Windows SmartScreen 警示屬正常現象。請先於 PowerShell 執行以下指令核對雜湊碼，確認完全一致後再點「其他資訊 → 仍要執行」：

```powershell
Get-FileHash .\TJCap-Setup-v3.2.0.exe -Algorithm SHA256
```

| v3.2.0 發布檔案 | 官方 SHA-256 |
| :--- | :--- |
| `TJCap-Setup-v3.2.0.exe` | `3fe48ce2dca238c1359107e9aaecef7316123e981b9f6c6fb95e0b20d6893e71` |
| `TJCap-Portable-v3.2.0.zip` | `6f6dd27cb884e11c789ccce81f778e93e8540d7f2f752fc8039a5f5ecf8c1cb1` |
| `TJCap-Companion-v1.0.0.apk` | `bc9049949a5c3432c8ea5f5dfda93049ddaa956e354cad5ed05e137f25c2c72d` |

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

---

<p align="center">
  如果 TJCap 幫你省下了一張擷取卡，歡迎點一顆 <b>⭐ Star</b> 或分享給也在實況手遊、iPad 繪圖的朋友！<br/>
  <a href="https://github.com/joey971018yt/TJCap-Vcam">GitHub Repo</a> ·
  <a href="https://joey971018yt.github.io/TJCap-Vcam/">Official Website</a> ·
  <a href="https://github.com/joey971018yt/TJCap-Vcam/issues">Report an Issue</a>
</p>

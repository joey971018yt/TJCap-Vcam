<p align="center">
  <img src="assets/hero_banner.png" width="820" alt="TJCap for iOS — Wired 2K+ 60fps USB Virtual Capture Card for Windows" />
</p>

<h1 align="center">TJCap for iOS v2.2.0</h1>

<p align="center">
  <b>繁體中文</b> ｜ <a href="README_EN.md"><b>English Documentation</b></a>
</p>

<p align="center">
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases/latest"><img src="https://img.shields.io/github/v/release/joey971018yt/TJCap-for-iOS?color=2563eb&label=Latest%20Release&logo=github" alt="Latest Release" /></a>
  <a href="https://github.com/joey971018yt/TJCap-for-iOS/releases"><img src="https://img.shields.io/github/downloads/joey971018yt/TJCap-for-iOS/total?color=10b981&label=Downloads&logo=windows" alt="Total Downloads" /></a>
  <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-0078D4?logo=windows" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/C%2B%2B-20%20Native-00599C?logo=cplusplus" alt="C++20 Native" />
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-blue.svg" alt="License: Apache-2.0" /></a>
</p>

<p align="center">
  <b>一條 USB 傳輸線取代實體擷取盒 — Windows 10 / 11 專用 iPhone / iPad 有線 2K+ 60fps 超低延遲虛擬擷取卡</b><br/>
  免實體擷取卡 · <b>免預裝 iTunes / Apple 裝置</b> · 免越獄 · 免裝手機 App · D3D11VA 硬體解碼與自動軟解自癒 · 原生直入 OBS / Discord / Zoom<br/>
  <sub>（原 <code>JCast for iOS</code>，自 <code>v2.0.0</code> 起正式更名為 <b>TJCap for iOS</b>）</sub>
</p>

---

## 🌟 為什麼選擇 TJCap for iOS？（與傳統方案對比）

| 比較項目 | **TJCap for iOS (開源免費)** | 無線 AirPlay 投屏軟體 | HDMI 實體擷取盒 + 轉接頭 |
| :--- | :--- | :--- | :--- |
| **硬體與軟體成本** | **\$0 免費開源 (Apache-2.0)** | 多數需付費訂閱／有浮水印 | 需花費 NT\$1,500 ～ NT\$5,000+ |
| **畫面延遲與流暢度** | **⚡ 有線 USB 直連 · 60fps (~1.6ms 解碼)** | 易受 Wi-Fi 干擾掉幀、音畫不同步 | 低延遲，但轉接頭發熱且線材繁雜 |
| **最高畫質與比例** | **💎 最高 2.8K / 3840p 原生比例滿版無黑邊** | 常強制壓縮 1080p 且帶黑邊 | 多鎖定 1080p 16:9（iPad 有大黑邊） |
| **前置安裝需求** | **🔌 免裝 iTunes、免裝手機端 App** | 需同網域 Wi-Fi / Bonjour | 需購買 Apple Lightning/USB-C 轉 HDMI |
| **OBS / Discord 整合** | **🎥 原生 DirectShow 雙路視訊 + 48kHz 音訊卡** | 需用「視窗擷取」易露桌面通知 | DirectShow / UVC 擷取 |

---

## 一、下載與安裝（免裝 iTunes！內建自動更新，日後於 App 內一鍵升級）

請直接前往本專案右側的 **[Releases（發布頁面）](https://github.com/joey971018yt/TJCap-for-iOS/releases/latest)** 下載：

1. **📦 正式安裝版 App（最推薦）：`TJCap-for-iOS-Setup-v2.2.0.exe`**
   - 雙擊執行安裝精靈，自動在**桌面**與**開始選單**建立帶有專屬圖示的 **「TJCap for iOS」** App，並自動註冊 DirectShow 虛擬擷取卡與微軟 WHQL 簽章驅動服務（舊版安裝用戶可於 App 內直接一鍵升級並保留設定）。
   - 內建 **GitHub Releases 自動更新功能**：日後有新版本時，App 內點擊 **`⬆️ 升級`** 即可自動驗證 `SHA-256` 並一鍵完成安裝包升級！
2. **📁 免安裝綠色便攜版 App：`TJCap-for-iOS-Portable-v2.2.0.zip`**
   - 解壓縮後直接雙擊資料夾內帶專屬圖示的 **`TJCap for iOS.exe`** 即可使用（同樣支援便攜版原地一鍵自動更新！）。

> **✨ 零前置作業（`v2.2.0` 全新升級）**：已內建獨立 **`usbmux + lockdownd` 信任配對引擎**，**不需預先下載安裝 iTunes 或 Apple 裝置（Apple Devices）即可直接使用**！若您的電腦原本已安裝 iTunes，TJCap 也會自動偵測並切換為共存模式，絕不互搶通道。

---

## 二、30 秒快速開始教學（免裝 iTunes、支援繁中／English 雙語、故障自檢與 OBS 直播）

1. 開啟桌面上的 **「TJCap for iOS」** App（啟動時會於背景自動檢查是否有新版更新；可隨時於主設定區右下角 **`🌐 語言 / Language`** 免重啟即時切換 **自動跟隨系統 / 繁體中文 / English**）。
2. 用 USB 線連接 iPhone / iPad、轉好您要直播的橫向或直向畫面並保持手機解鎖：
   - App 會自動辨識目前的 **USB 接口與線材速率**（如 `USB 3.2 10Gbps` / `USB 3.0 5Gbps` / `USB 2.0 480Mbps`），並在下拉選單開放對應的**可選最大解析度上限**（開始傳輸後會全程鎖定您選取的解析度，不會在直播途中自動變動）。
3. 選好想要的解析度上限後，點擊 **`🚀 智慧一鍵啟動`** 按鈕（首次連接電腦時，手機跳出 **「要信任這部電腦嗎？」** 請點選 **「信任」** 並輸入鎖屏密碼，一次信任永久記憶）：
   - **🩺 智慧故障偵測與一鍵報錯中心**：自動執行 **9 項系統與 USB 環境自檢**（內建免 iTunes 配對引擎狀態、攔截缺檔、Zadig 驅動衝突、HVCI／Code 39 自動回滾保護 `TJCAP-E205`、通道佔用等 `TJCAP-E101`～`E503` 異常，且遇 GPU `D3D11VA` 異常時自動無縫降級 CPU 軟解不斷播）；點擊 **`🩺 診斷報錯`** 即可查看雙語逐步排除教學、複製／匯出**自動隱私脫敏報告**或一鍵開啟 GitHub Issue 回報！
   - **📊 即時串流健康度儀表板**：控制台中央深色儀表板即時顯示 **`FPS` 幀率折線圖**、**`Mbps` 碼率與峰值流量**、**`ms` 微秒級解碼與管線延遲** 及 **智慧健康度診斷（點擊第 4 欄可直接開啟診斷中心）**。
   - **🎬 直接預覽／當外接螢幕（免開 OBS）**：點擊 **`🖥 獨立大視窗`**（或雙擊預覽畫面）彈出 **`TJCap Live Monitor`** 獨立視窗，按 **`F11`** 切換無邊框全螢幕、**`Tab` / `F3`** 切換全螢幕健康度 HUD、**`Ctrl+T`** 永遠置頂！
   - **📸 一鍵原畫質無損截圖（`F12`）**：隨時點擊 **`📸 原畫質截圖`** 或按 **`F12`**，擷取 **1:1 原始 2K+ 滿版畫質**儲存為無損 PNG（存於 `圖片\TJCap Screenshots`，點 `📂 圖庫` 即開），並同步複製到剪貼簿直接 `Ctrl+V` 貼上！
4. **連接 OBS Studio 直播／錄影**：開啟 OBS ➔ 新增「視訊擷取裝置」➔ 選擇 **`TJCap for iOS (Video)`**（保持「裝置預設值」即可自動抓滿版原生比例、零黑邊！）；往下捲動勾選「使用自訂音訊裝置」➔ 選擇 **`TJCap for iOS (Audio)`**。

---

## 三、USB 接口速率自動辨識與最大解析度選項分級

> **設計原則**：僅在**開始擷取前**依據偵測到的 USB 接口速率動態開放「可選最大解析度選項」；**一旦開始投影傳輸即全程鎖定所選解析度，絕不在傳輸途中動態切換**，確保直播畫布穩定不閃爍。

| 偵測到的 USB 接口／線材速率 | 開放之最高可選解析度上限 | 可選項目說明 |
| :--- | :--- | :--- |
| **⚡ USB 3.x (`5 / 10 / 20 Gbps`)** | **最高 `3840p` 無上限** | 解鎖 `🌟 原生極限無上限 (3840p)`（完整釋放 iPhone Pro Max `2868×1320`、iPad Pro `2752×2064`），並保留 `2560p` / `1920p` / `1280p` 及固定 16:9 畫布供自由選取 |
| **🔌 USB 2.0 (`480 Mbps`)**<br/>*(Lightning 或一般 USB-C 充電線)* | **最高 `2K (2560p)`** | 自動隱藏超負荷的 `3840p` 選項，提供 `💎 2K 高畫質上限 (2560p)`、`✨ 1080p 穩定推薦 (1920p)`、`⚡ 720p (1280p)` 與固定 16:9 畫布 |
| **⚠️ USB 1.1 (`1.5 / 12 Mbps`)** | **最高 `720p (1280p)`** | 僅開放 `⚡ 720p (1280p)`、`📱 540p (960p)` 與固定 `1280×720` 畫布，避免低速集線器卡頓斷流 |

---

## 四、版本更新日誌 (Changelog)

完整歷史紀錄請參閱 **[CHANGELOG.md](CHANGELOG.md)**：

* **`v2.2.0` (2026-11-30)**：新增 **🔌 免裝 iTunes / Apple Devices 內建獨立信任配對引擎**！採用純 Windows 原生 `BCrypt` X.509v3 憑證簽發＋內建 `usbmux` (v1/v2) 與 `lockdownd` 握手核心，全新電腦免裝任何 Apple 軟體即可喚起手機「信任這部電腦」並永久記憶配對；同時具備雙模式自動退讓保護，與已裝 iTunes 的電腦 100% 零衝突共存。
* **`v2.1.0` (2026-11-29)**：全面升級 **🎨 Midnight Dark Studio 深色工作站 UI**（Win10/11 原生深色標題列與圓角、自繪圓角按鈕／切換開關／深色下拉選單、漸層遙測卡片與暗色彈窗），並完成 **🛡️ 7 項 USB 接口權限與衝突防罷工加固**（攔截 Zadig 驅動自我堆疊、HVCI／Code 39 掛載異常自動回滾 `TJCAP-E205`、嚴格限定一般模式 iOS PID、修正 USB 釋放順序與可中斷連線、單一實例防搶佔、跨權限共享記憶體修正與 9 項系統診斷）。
* **`v2.0.0` (2026-11-27)**：正式更名為 **「TJCap for iOS」**！全面升級主程式 (`TJCap for iOS.exe`)、安裝包／便攜包、GitHub 專案 (`joey971018yt/TJCap-for-iOS`)、DirectShow 虛擬擷取卡 (`TJCap for iOS (Video)` / `(Audio)`，保留相同 COM `CLSID`)、診斷代碼 (`TJCAP-E101`～`E503`)、截圖資料夾 (`TJCap Screenshots`) 與設定無縫遷移。
* **`v1.9.0` (2026-11-27)**：新增 **🌐 介面語言設定選項（自動跟隨系統 / 繁體中文 / English）**，支援免重啟即時無縫切換主控制台、健康度儀表板、獨立大視窗 HUD／選單、故障診斷報錯與自動更新視窗。
* **`v1.8.0` (2026-11-27)**：新增 **🩺 智慧故障偵測與一鍵診斷報錯中心**（全鏈路錯誤碼解析、**GPU `D3D11VA` 異常自動無縫降級 CPU 軟解自癒**、**自動隱私脫敏報告複製／匯出／一鍵 GitHub Issue 回報**）。
* **`v1.7.0` (2026-11-27)**：新增 **📊 四欄式即時串流健康度儀表板（即時 `FPS` 折線圖 / 傳輸碼率 `Mbps` / 微秒級解碼延遲 `ms`）** 及獨立全螢幕視窗 **`Tab` / `F3` 即時健康度 HUD**。
* **`v1.6.0` (2026-11-26)**：新增 **🎬 內建極低負載即時預覽視窗**、**🖥 獨立可縮放／無邊框全螢幕外接螢幕視窗 (`F11`)** 與 **📸 一鍵 1:1 原畫質 2K+ 無損 PNG 截圖＋自動複製剪貼簿 (`F12`)**。

---

## 五、開源授權與致謝 (License & Star)

- 本專案原始碼採用 **[Apache License 2.0](LICENSE)** 開源授權條款發布（詳見 [LICENSE](LICENSE)、[NOTICE](NOTICE) 與 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)）。
- ⭐ **如果 TJCap for iOS 幫您省下了一張擷取卡的費用，歡迎在右上角點一顆 Star 支持專案持續進化，並分享給有需要的實況主與朋友！**

# Changelog

紀錄 **TJCap**（由 `TJCap for iOS` 與 `TJCap for Android` 合併，原 `JCast for iOS`）各版本的功能與問題修正。

---

## [v3.0.0] - 2026-12-03

### Added
- **合併 Android 版並更名為 `TJCap`**：將原本的 `TJCap for iOS` 與 `TJCap for Android` 整合為單一 Windows 應用程式（`TJCap.exe`），共用單一 DirectShow 虛擬擷取卡 `TJCap (Video)` 與 `TJCap (Audio)`（沿用原有 COM `CLSID`，既有 OBS 場景無須重新建立）。
- **非侵入式背景偵測與手動模式切換**：於設定區頂部新增「裝置模式」切換按鈕（`iOS (iPhone / iPad)` / `Android`），背景同步偵測雙平台 USB 裝置並顯示提示文字，但絕不自動誤切模式，避免多裝置誤判；選擇狀態儲存於 `HKCU\Software\TJCap\PlatformMode`。
- **完整 Android 有線擷取管線**：
  - 內建零驅動過濾 ADB 直連引擎（`runtime/adb.exe` + `runtime/tjcap-server.jar`），免安裝手機 App，支援最高 `3840p`、`60 / 120 FPS`、鎖定方向 / 自動旋轉，預設手機自動靜音並由電腦與 OBS 發聲（支援智慧攔截、系統混音、雙端同步與純畫面四種模式）。
  - 內建 `TJCap Companion APK` + USB AOA 免開 USB 偵錯備援通道與「取得 APK」快速定位按鈕。
- **11 項雙平台系統診斷**：新增 Android 專屬錯誤碼（`TJCAP-E105`、`E206`–`E209`、`E305`–`E306`、`E504`）與雙平台繁中 / 英文診斷報告，脫敏規則新增 `adb -s <serial>` 與 Linux 家目錄路徑遮罩。

### Changed
- **升級電腦音訊監聽引擎 (`WASAPI`)**：預設選項改為「跟隨 Windows 預設播放裝置」，支援耳機與藍牙裝置熱切換自動重連，並改用 CoreAudio Endpoint GUID（`id:<GUID>`）精準比對多語系裝置名稱；同時保留 OBS 靜音直出與 VB-Audio Virtual Cable 選項。
- **安裝與修復安全性**：`ios_vcam_driver_setup.exe` 嚴格區分 iOS 與 Android 驅動策略 — 僅於 Apple iOS 父裝置掛載 `libusb0` 過濾層，並主動清除非 Apple 裝置上的殘留過濾層；Android 預設維持零核心過濾層。
- **CI 發布條件**：`.github/workflows/windows-msvc-build.yml` 改為僅在明確推送版本標籤（`v*`）時發布 GitHub Release，一般分支與 PR 僅執行編譯、測試與封裝驗證。

---

## [v2.2.1] - 2026-11-30

### Fixed
- **修復 `libusb_open` 報錯 `-5 (Entity not found)`**：在 `usb_ios_transport.cpp` 新增直接呼叫 `libusb0.dll` 的 USB 傳輸後端作為主要路徑，繞過 `libusb-1.0` 在 `usbccgp` 複合裝置上忽略 `UpperFilters=libusb0` 的問題，不需 `libusbK.dll` 或 UsbDk。
- **修正診斷錯誤分類**：`libusb_open` 的 `code -5 (Entity not found)` 改歸類為 `TJCAP-E202`，不再誤判為 `TJCAP-E203`（權限遭拒）。

---

## [v2.2.0] - 2026-11-30

### Added
- **內建免 iTunes 信任配對引擎**（`ios_standalone_pair` / `ios_pair_crypto` / `ios_lockdown_plist`）：實作 `usbmux`（v1 / v2）偽 TCP（Port 62078）與 `lockdownd` 配對協定，未安裝 iTunes 或 Apple 裝置的電腦可直接插線喚起手機「信任這部電腦」並完成配對。
- **Windows 原生憑證簽發**：使用系統內建 CNG（`bcrypt.dll`）產生 RSA-2048 金鑰與 `Root / Host / Device` X.509v3 憑證，不依賴外部加密 DLL。
- **配對紀錄保存與復用**：`SystemBUID` 與配對檔儲存於 `%LOCALAPPDATA%\TJCapForiOS\Pairing\`，重插免重複授權；若系統已有 `%ProgramData%\Apple\Lockdown\` 配對紀錄則直接唯讀驗證。

### Changed & Fixed
- **雙模式退讓機制**：啟動前檢查 `Apple Mobile Device Service`，若原廠服務執行中則不介入 `usbmux`；獨立配對模式下完成 `StartSession` 後立即釋放介面再切換至 QuickTime 組態，不做背景常駐。
- **隱私脫敏擴充**：診斷報告新增 36 字元 `HostID / SystemBUID` UUID 遮罩（保留已知 DirectShow `CLSID`）。
- **介面與文件文案精簡**：全面移除冗贅口號與裝飾性圖示，簡化按鈕、選單與診斷說明。

---

## [v2.1.0] - 2026-11-29

### Added
- **深色介面改版**：主視窗、獨立監視器、更新視窗與診斷視窗改為深色主題（`#0D1117` / `#151B24`），整合 Win10/11 原生深色標題列、自繪圓角按鈕、切換開關與深色下拉選單。
- **新增 `TJCAP-E205` 與第 9 項系統檢查**：補充 USB 權限、程序提權狀態、Windows 核心隔離（HVCI）與裝置管理員 PnP 錯誤碼檢查。

### Fixed
- **阻擋 Zadig 驅動堆疊**：偵測到父裝置功能驅動為 `winusb` / `libusbk` / `libusb0` 時中止掛載（退出碼 `3`），避免驅動衝突。
- **掛載異常自動回滾**：重啟 USB 節點後透過 `CM_Get_DevNode_Status` 檢查狀態，若回報 `DN_HAS_PROBLEM`（如 HVCI 封鎖產生 Code 39），立即移除 `UpperFilters` 並還原節點（退出碼 `2`）。
- **嚴格篩選 iOS 一般模式 PID**：僅操作 `PID 0x1290–0x12AF` 父節點，排除 `&MI_` 子介面、DFU（`0x1227`）與恢復模式（`0x1281`）。
- **修正 USB 關閉順序與連線中斷回應**：調整為先 `release_interface` 再還原 `usbmux` 組態，連線等待期間支援即時中斷，並加入單一實例 Mutex 與跨權限共享記憶體安全描述符。

---

## [v2.0.0] - 2026-11-27

- 專案與執行檔更名為 **TJCap for iOS**（`TJCap for iOS.exe`、`joey971018yt/TJCap-for-iOS`）。
- DirectShow 裝置名稱更新為 `TJCap for iOS (Video)` 與 `TJCap for iOS (Audio)`（保留原 COM `CLSID`，相容既有 OBS 場景）。
- 診斷碼前綴改為 `TJCAP-E101`～`E503`（相容舊版 `JCAST-` 解析），自動繼承舊版語言設定並在覆蓋安裝時清理舊捷徑。

---

## [v1.9.0] - 2026-11-27

- 新增介面語言切換（自動跟隨系統 / 繁體中文 / English），儲存於 `HKCU\Software\TJCapForiOS\Language`，支援免重啟即時套用。

---

## [v1.8.0] - 2026-11-27

- 新增結構化錯誤碼（`E101`–`E503`）、環境預檢與診斷視窗，支援複製隱私脫敏報告（遮罩本機帳號路徑與手機序號）與預填 GitHub Issue。
- 新增 `D3D11VA` 硬體解碼異常（如顯卡 TDR）時自動切換至 CPU 軟體解碼。

---

## [v1.7.0] - 2026-11-27

- 新增四格串流遙測面板（FPS、Mbps 碼率、解碼與管線延遲 ms、串流狀態）與獨立監視器 `Tab` / `F3` 懸浮 HUD。

---

## [v1.6.0] - 2026-11-26

- 新增主視窗即時預覽、`TJCap Live Monitor` 獨立視窗（`F11` 無邊框全螢幕、`Ctrl+T` 置頂）與 `F12` 原解析度 PNG 截圖（同步寫入剪貼簿）。

---

## [v1.5.1] - 2026-11-26

- 強化執行期安全性：移除工作目錄 DLL 搜尋（`CWE-427`）、限制更新下載網域白名單並純化暫存路徑（`CWE-22`），MSVC 啟用 `/guard:cf`、`/CETCOMPAT`、`/HIGHENTROPYVA` 與 `/NXCOMPAT`。
- 新增 `THIRD_PARTY_NOTICES.md`。

---

## [v1.5.0] - 2026-11-26

- 新增基於 `WinHTTP` 與 `BCrypt` SHA-256 驗證的 GitHub Releases 自動更新功能（支援安裝版升級與便攜版原地替換）。

---

## [v1.4.0] - 2026-11-26

- 更名為 `JCast for iOS`；新增擷取前依 USB 連接埠速率（USB 3.x / 2.0 / 1.1）分級開放最大解析度選項。

---

## [v1.3.0] - 2026-11-26

- 新增應用程式圖示（`assets/app_icon.ico`）、Inno Setup 安裝檔與便攜版壓縮包。

---

## [v1.2.0] - 2026-11-26

- 支援 2K+ 裝置原生解析度與長寬比自適應（`--res native`），升級 `IosUsbVcamSharedMemV2` 共享記憶體結構。

---

## [v1.1.0] - 2026-11-26

- 新增 Win32 圖形介面、電腦端音訊監聽裝置選擇，並改以 Visual Studio MSVC 原生建置。

---

## [v1.0.0] - 2026-11-26

- 初版發布：實作 Apple QuickTime / Valeria（`SubClass 0x2A`）USB 擷取、`libusb0` UpperFilter 掛載、`D3D11VA` H.264 解碼與 DirectShow 視訊／48kHz 音訊虛擬裝置。

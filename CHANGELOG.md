# Changelog

紀錄 **TJCap**（由 `TJCap for iOS` 與 `TJCap for Android` 合併，原 `JCast for iOS`）各版本的功能與問題修正。

---

## [v3.2.2] - 2027-01-01

### 這次更新對你有什麼幫助？

- 使用 Android 免 USB 偵錯模式時，安裝版、免安裝版和下載頁都提供相同的 Companion v1.0.1，不用再選擇正式版或測試版。
- 手機取消音訊或拒絕錄音權限後，仍可傳送畫面。錄音中斷時會嘗試恢復，重新連線時也會分開處理新舊串流。
- **已安裝 Companion v1.0.0 或測試版的使用者**，請先解除安裝手機上的舊版一次，再安裝 v1.0.1 並重新授權。解除安裝會清除該 App 的本機資料。之後使用相同簽章的新版可直接更新。
- 使用 ADB 或 iPhone、iPad 的使用者只需更新 Windows 程式。

### 技術與驗證

- Companion v1.0.1（versionCode 101）改用固定發行簽章。GitHub Actions 執行 AOA 授權與封包測試，簽署 APK，再供兩種 Windows 套件及獨立下載共用。
- Windows GUI、驅動工具與安裝程式同步更新 APK 搜尋及舊檔清理流程。USB AOA 啟動時檢查 START 與 HELLO，音訊擷取同時尊重手機選項、主機要求與系統授權。
- 發佈流程包含 Rust 測試、Clippy、Windows x64 MSVC 建置與整合測試。請用 SHA256SUMS.txt 核對檔案。手機、藍牙及 OBS 長時間實機測試仍待完成。

## [v3.2.1] - 2027-01-01

- Windows 先鎖定擷取程序再初始化共享記憶體，避免第二個程序中斷現有串流。共享權限限於目前使用者及 SYSTEM。
- Android ADB 預設保留通訊路由，新增只調整媒體的遊戲模式。AudioGuard 不再自動解除靜音。
- USB AOA 檢查啟動封包與手機回覆。iOS 和 Android 保留音訊時間戳記，對小幅音畫偏移做漸進校正。
- Windows 套件保留原簽章 Companion v1.0.0。選用的 Companion 修復測試版另行提供，改善錄音授權、重連和音訊恢復。測試版簽章不同，不能覆蓋正式版，請使用測試裝置。
- 尚未完成手機實機、OBS、Discord 與藍牙路由的長時間驗證。

## [v3.2.0] - 2026-12-25

### Refactored (Memory-Safe Rust Core `tjcap_core`)
- **完成全 5 階段底層核心 Rust 重構（零外部 crate 依賴、零功能回歸）**：導入純 `std` 靜態函式庫 `rust/tjcap_core`（panic-safe `catch_unwind` C ABI 邊界，MSVC `/MT` 靜態連結），在不影響既有功能與共享記憶體二進位 ABI 的前提下，全面將高風險二進位協定解析、影像熱路徑與統計演算法移轉至記憶體安全的 Rust 核心：
  1. **Phase 1 — Android 串流協定**：移轉 Android ADB（scrcpy v5.0.1 視訊／音訊封包狀態機）、USB AOA 封包重同步與 H.264 SPS NALU 掃描至 `android_protocol.rs`。
  2. **Phase 2 — iOS QuickTime / CoreMedia 協定**：移轉 QuickTime Valeria 握手與封包重同步狀態機、CoreMedia CMIO 二進位編解碼、零拷貝 SampleBuffer 解析、H.264 SPS 位元流解碼與 AVCC→Annex-B 轉換至 `coremedia.rs` / `qt_session.rs`。
  3. **Phase 3 — 配對 Plist、更新檢查與診斷核心**：移轉 iOS Lockdown XML Plist 序列化／解析與 Base64、SemVer 與 RFC 8259 GitHub Releases JSON 解析器，以及 12 階段管線追蹤、錯誤碼分類與 PII 隱私去敏引擎至 `lockdown_plist.rs` / `updater.rs` / `diagnostics.rs`。
  4. **Phase 4 — NV12 縮放與位元等價 SSE2 色彩轉換熱路徑**：移轉等比例縮放／黑邊填充、動態彩條產生器，以及與純量位元一致（bit-exact）之 x86-64 SSE2 BT.709 `NV12 → YUY2 / BGRA32 / RGB24 / Bilinear` 轉換至 `image_convert.rs`。
  5. **Phase 5 — 共享記憶體 IPC 環形緩衝與影格時間統計**：移轉 65,536 幀 SPMC 音訊環形緩衝跨邊界拷貝、Frame-Time Graph 三向掉幀歸因與 P99 / `1% Low` 統計、串流健康度 EMA 評級與 4×2 自適應解析度對齊至 `shared_ipc_algo.rs`（保留 C++ fallback 與 OS 映射薄層）。
- **自動化測試與 CI 強化**：新增 22 項 Rust 單元測試（與既有 18 項 C++ 整合測試共同納入 Windows MSVC CI 驗證，並啟用 `cargo clippy --all-targets -- -D warnings` 零警告門禁）。

---

## [v3.1.1] - 2026-12-24

### Fixed (Android Audio)
- **修復 Android 遊戲開麥時音訊切回手機喇叭、電腦無聲問題（`AudioGuard` 動態路由鎖定）**：
  - 新增輕量級 Android 端守護模組 [`runtime/tjcap-audio-guard.jar`](runtime/tjcap-audio-guard.jar)（由 `src/android_server/com/tjcap/server/` 編譯產生），於 Android 13+（API 33+）利用 ADB `com.android.shell` 既有 `MODIFY_AUDIO_ROUTING` 權限，免 Root、免裝手機 App 即時監聽 `AudioManager.OnModeChangedListener` 與 `OnCommunicationDeviceChangedListener`。
  - 當手遊（PUBG / CODM / 傳說對決 / 和平精英 / Discord 語音等）開麥進入 `MODE_IN_COMMUNICATION` 時，動態掃描支援語音通話與媒體遊戲之 `AudioProductStrategy`，即時將輸出路由鎖定至 `REMOTE_SUBMIX`（並執行防搶道複檢），確保遊戲音效與隊友語音持續送往電腦／OBS、手機喇叭保持靜音不回音，且手機麥克風可正常收音講話。
  - 內建獨立 `setsid()` 清理守護行程（`TjCapAudioCleanup`）與 JVM ShutdownHook，即使遊戲開麥中途直接拔除 USB 線，也會立即呼叫 `removePreferredDeviceForStrategy()` 還原手機原生通話路由。
  - 內建 Samsung One UI / OEM `REMOTE_SUBMIX` 獨立 0 音量保護：僅在確認目前路由為 `REMOTE_SUBMIX`（絕不動到手機實體喇叭）且音量為 0 時自動解除靜音。
- **GUI 與診斷更新**：Android 預設音訊模式更新為「僅電腦 / OBS 發聲（遊戲開麥防切道・推薦）」（原智慧播放攔截模式仍保留於第二項）；即時將 `[TJCap-AudioGuard]` 與 Android server 警告轉發至主介面日誌，並於系統診斷第 9 項顯示 `AudioGuard` 就緒狀態。

---

## [v3.1.0] - 2026-12-06

### Added
- **即時影格時間折線圖（RivaTuner 風格 Frame-Time Graph HUD）**：在獨立監視器（`LiveMonitorWindow`）的 `Tab` / `F3` 數據 HUD 中加入半透明暗玻璃即時影格時間折線圖（按 `G` 可隨時在完整折線圖與精簡單行條之間切換，亦加入右鍵選單），同時顯示即時 FPS、`1% Low FPS`、P99 影格時間、PC 瞬時解碼耗時長條圖與各類抖動計數。
- **三類掉幀根因逐幀自動判定**：於共享記憶體尾端追加零偏移鎖免 256 格每幀時序環形緩衝區（`FrameTimeSample`），逐幀比對主機到達間隔、手機端原始 PTS 間隔與 PC 瞬時解碼／縮放耗時，並以顏色分段著色曲線一眼分辨：
  - **綠色（流暢穩定）**：60fps（`16.7ms`）或 120fps（`8.3ms`）預算內低抖動輸出。
  - **天藍色（手機端 VFR）**：靜態省電、ProMotion 降頻或 30fps App（手機端 PTS 間隔同步拉長、PC 解碼快速）。
  - **琥珀黃（USB 線材抖動）**：手機端穩定輸出但主機到達偏離 PTS 或停頓後堆疊突發，圖上並標出手機 PTS 基準點以直觀對照落差。
  - **珊瑚紅（PC 解碼負載）**：單幀 PC 解碼／縮放管線超標或解碼器掉包。
- **自動化測試強化**：新增 `TestFrameTimeGraphClassificationAndShmRing`（共 17 項跨平台單元測試），覆蓋 60/120fps 分類規則、P99 / `1% Low` 統計與 300 幀跨圈 SHM 環形讀寫驗證。

---

## [v3.0.1] - 2026-12-04

### Performance & Smoothness
- **雙平台 USB / ADB 接收與 H.264 解碼完全解耦（非同步解碼管線 + 零拷貝移交）**：新增泛型 `BoundedVideoDecodeQueue<PacketT>`（容量 2 幀、滿載時優先淘汰最舊非 IDR 影格以保留關鍵影格）與獨立 MMCSS 解碼執行緒 `video_decode_worker`，同步套用於 **iOS (`RunIosCaptureLoop`)** 與 **Android (`RunAndroidCaptureLoop` ADB 60/90/120fps + USB AOA)**，徹底防止 H.264 解碼、GPU→CPU 回讀與 NV12 縮放阻塞 USB Bulk IN / ADB 網路讀取、音訊串流與時脈回覆；iOS 端新增零拷貝 `CoreMediaCodec::ParseSampleBufferView`，雙平台視訊回呼皆改採 move 語意零拷貝移交，Android `ContainsH264SpsNalu` 改以 `std::memchr` 加速，ADB 音訊執行緒掛載 MMCSS `Pro Audio` 優先權，並強化 `MfH264Decoder` 跨執行緒診斷安全。
- **位元精確 SSE2 SIMD 向量化 + 查表快取影像管線**：重寫 `image_convert.cpp`，以純 x86-64 SSE2 實作與純量位元一致（bit-exact）之 BT.709 `ConvertNV12ToYUY2`（16 像素/迴圈）、`ConvertNV12ToBGRA32TopDown`、`ConvertNV12ToRGB24BottomUp` 與 `SampleNV12ToBGRA32Bilinear`（8 像素/迴圈）；`ScaleAndLetterboxNV12` 導入 `thread_local` 水平查表快取、消除 UV 內迴圈百萬次 64 位元除法，並於比例吻合時略過整幀黑邊 `memset`（2K@60fps 省下約 330 MB/s、2K@120fps 省下約 660 MB/s 記憶體頻寬）。
- **跨行程影格喚醒事件 + 音訊環狀緩衝 `memcpy` + WASAPI MMCSS**：`SharedCaptureProducer`／`SharedCaptureConsumer` 新增低完整性 ACL Windows Named Events（`_EvtDShow`／`_EvtPreview`）與 `WaitForNewVideoFrame`；DirectShow `VideoOutputPin::PushLoop` 改為事件相位鎖定喚醒，消除 OBS 端 0–16.7ms 相位抖動（畫面靜止 VFR 期間維持穩定 60fps CFR）；音訊環狀緩衝改為 1–2 次連續 `memcpy`，並於 `WasapiAudioRouter::WorkerLoop` 補上 MMCSS `Pro Audio`（`TIME_CRITICAL`）優先權。
- **消除預覽與獨立監視器 GDI 記憶體震盪與 `WM_TIMER(16)` 瓶頸**：新增 `CachedGdiBackbuffer` 持續重用離屏 `HDC`/`HBITMAP`（消除全螢幕 2K 60–120fps 每秒 0.8–1.6 GB 的 GDI 點陣圖反覆配置）並改以 `SetDIBitsToDevice` 與零配置 `PatBlt` 繪製黑邊；`LiveMonitorWindow` 將 `NV12→BGRA32` 縮放移至事件驅動背景執行緒 `sampler_thread_`，徹底擺脫 Windows 15.6ms `WM_TIMER` 量化抖動並解鎖 Android 90/120fps 高更新率獨立監視器輸出。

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

## [v2.2.6] - 2026-12-03

### Performance & Smoothness
- **解除 GUI 每 2 秒定期微卡頓**：將 `ProbeSystemHealth`（`SetupDi` USB 裝置樹、SCM 服務與檔案檢查）與待機 USB 速率偵測改至背景執行緒非同步執行（`StartAsyncHealthProbe` + `kWmHealthProbeDone`），並在擷取進行中停用 2 秒週期性掃描，徹底消除預覽與獨立監視器的定期頓挫；啟動擷取前自動等待背景探測結束，確保零 USB 競爭。
- **降低串流延遲（`FEED` 先送 `NEED` 再解碼）**：收到完整 `FEED` 封包後，在維持嚴格 1:1 協定流控前提下先送出下一幀 `NEED` 再進入 H.264 解碼，讓 iOS 端傳輸與 PC 端解碼重疊並行。
- **消除 IDR 關鍵影格重複轉換與 `rx_buffer_` 頻繁搬移**：`CoreMediaCodec::ConvertAvccToAnnexB` 支援單趟條件式補齊 `SPS/PPS`（`only_prepend_on_idr`），省掉 IDR 關鍵影格 50% 的記憶體分配與拷貝；`QtStreamSession::FeedUsbBytes` 改為 `rx_read_offset_` 滑動視窗緩衝，避免每個 USB 分片觸發線性 `memmove`。
- **DirectShow 虛擬擷取卡免雙重拷貝 + 靜止畫面快取 + 防撕裂校驗**：`SharedCaptureConsumer` 新增零中轉拷貝介面 `VisitLatestNV12Frame`（內含前後 `frame_seq` Seqlock 一致性重試），OBS 1:1 `NV12` 模式改為單次 `memcpy` 直寫樣本緩衝並移除每路來源約 14.7 MB 中轉記憶體；需要縮放或 YUY2/RGB24 轉色時於 iOS 畫面靜止（VFR）期間直接重用快取，大幅降低待機與低動量場景 CPU 佔用。
- **Windows MMCSS 多媒體執行緒優先權**：新增 `ScopedMmcssPriority`（動態載入 `avrt.dll`，無額外相依），於 `ios_vcam_host` 串流迴圈及 DirectShow 視訊／音訊推流執行緒掛載 MMCSS 優先權，在遊戲或 OBS 編碼吃滿 CPU 時維持穩定 60fps 與 48kHz 音訊。

---

## [v2.2.5] - 2026-12-02

### Added
- **12 階段黑盒子連線與握手追蹤系統（`S01..S12` 精準定位）**：於 `usb_ios_transport`、`ios_standalone_pair`、`qt_session`、`mf_h264_decoder` 與 `host_main` 全面植入結構化階段遙測（`[Stage Sxx|PASS/WAIT/SKIP/FAIL]`），完整涵蓋 USB 列舉槽位、即時 `GET_DESCRIPTOR` 組態清單、`USBMux/TCP:62078`、裝置機型/iOS 版本/TLS 1.2 驗證、`0x52` 重列舉追蹤（含 `saw_detach`）、組態 #5 切換與常駐信任、`0x2A` 認領與非同步 URB 佇列、QuickTime 4 階段握手（`PING/CWPA/AFMT/CVRP`）及首張 `FEED` / H.264 NV12 解碼輸出；自動保留主機重試前的上一次失敗階段與原因。
- **底層計數器快照（`[DiagDump]`）與 GPU 解碼器資訊**：於 `OpenAndClaim` 失敗、9 秒無影格看門狗逾時與 Bulk 讀取迴圈提前結束時，自動輸出 USB 傳輸計數器（URB/TX/RX/clear_halt）、QuickTime 協定計數器（封包、FourCC 編碼、SPS/PPS、重同步略過位元組）與 D3D11 GPU 名稱/VRAM/HRESULT 狀態。
- **Apple USB PnP 裝置樹與驅動堆疊 X 光掃描**：診斷報告新增唯讀 PnP 掃描區塊，列出所有 `VID_05AC` 父子節點之硬體 ID、功能驅動、`UpperFilters`/`LowerFilters`、驅動版本/日期/INF、裝置管理員狀態碼與父層 USB Hub/控制器，並彙整 `libusb0`/`usbaapl64`/Apple 服務狀態、驅動與 DLL 檔案版本及配對紀錄庫筆數（自動遮罩本機帳號與裝置序號）。
- **獨立工作階段追蹤緩衝與擴充報告容量**：主視窗針對單次有線擷取獨立保存非 `[Stream]` 的結構化診斷事件（不受日誌視窗清空影響），並將診斷報告內附日誌上限由 5.5 KB 提升至 24 KB。

---

## [v2.2.4] - 2026-12-01

### Fixed
- **修復 `0x52` 重列舉後因 `libusb0.dll` 舊描述子快取導致找不到 `SubClass 0x2A` 介面的問題**：`libusb0.dll` 的 `usb_find_devices()` 僅比對過濾裝置檔名（`\\.\libusb0-0001--0x05ac-0x12ab`），當 iPad / iPhone 在兩次輪詢間完成斷開與重連並沿用同一槽位時，`libusb0.dll` 會丟棄新項目並永久保留舊的 4 組態 `dev->config` 快取。新增 `InspectLiveDeviceConfigs0` 與 `AccumulateRawUsbConfigDescriptor`，改由開啟的控制代碼直接發送 `GET_DESCRIPTOR (0x80/0x06)` 讀取即時組態描述子，立即識別組態 5（`SubClass 0x2A`）。
- **修正 `0x52` 啟動切換時序與錯誤分類**：關閉配對控制代碼後改以全新控制代碼單次送出 `0x40/0x52`（移除在斷開瞬間連續送出 `0xC0/0x52` 造成延遲錯過重列舉視窗的問題），並在偵測到組態 5 後等待 Windows PnP 穩定；若已通過信任驗證但組態切換逾時，改歸類為 `TJCAP-E302` 並附帶即時組態數診斷資訊。

---

## [v2.2.3] - 2026-12-01

### Fixed
- **修復信任配對成功後仍無畫面（`TJCAP-E303`）之 `libusb0` USB 2.0 Data Toggle 錯位問題**：將 `libusb0.dll` 同步 `usb_bulk_read`（每次 100ms 逾時皆會呼叫 `ABORT_ENDPOINT` + `RESET_ENDPOINT` 重置主機端 `DATA0/DATA1` 位元，導致 iOS 第二個握手封包 `SYNC CWPA` 被 xHCI 視為重複封包靜默丟棄）全面改為 4 槽 `64KB` 非同步管線化佇列（`usb_reap_async_nocancel`），逾時不取消 URB、不破壞端點資料位元。
- **補齊標準 USB 線路級 `CLEAR_FEATURE(ENDPOINT_HALT)` 端點喚醒**：認領 `QuickTime` (`SubClass 0x2A`) 介面時，明確透過 `usb_control_msg(0x02, 0x01, 0x0000, ep)` 向 Bulk IN / Bulk OUT 發送標準控制封包喚醒 iOS 媒體端點（取代 Windows xHCI 下不會送出線路封包的 `usb_clear_halt`）。
- **維持組態 5（Valeria）雙控制代碼 `usbmux` 常駐連線與失敗重置機制**：切換至組態 5 後，以獨立第二個 `libusb0` 控制代碼完成 `StartSession` + Schannel TLS 1.2 驗證並保持 `usbmux` 介面常駐讀取（對齊 `usbmuxd` 行為），避免釋放介面導致 iOS 撤銷 `TrustedHostAttached` 狀態；若 `usbmux` 初始化重試則自動循環切換組態以重新取得 `0xFEEDFACE` 版本交握，且不再靜默忽略組態 5 驗證失敗。
- **新增 QuickTime 4 階段握手日誌與精準 `TJCAP-E303` 階段提示**：即時輸出 `[QT] Handshake 1/4 (PING) .. 4/4 (CVRP) -> First FEED` 里程碑，並修正 `TJCAP-E303` 在已信任狀態下仍提示點擊「信任」的誤導訊息。

---

## [v2.2.2] - 2026-12-01

### Fixed
- **修復免 iTunes 獨立配對 `lockdownd` 立即斷線（`RST`）與連帶 `TJCAP-E303`**：`usbmux` 偽 TCP 資料封包改為僅帶 `TH_ACK (0x10)` 旗標（移除會觸發 iOS `usbmux` 強制 `RST` 的 `TH_PUSH`），結束連線改送 `TH_RST (0x04)`；配對失敗時不再靜默吞掉錯誤並強切 QuickTime 組態，避免裝置未信任卻進入 8.5 秒逾時 `TJCAP-E303`。
- **補齊 `StartSession` 原生 Windows Schannel TLS 1.2 雙向憑證驗證**：收到 `EnableSessionSSL = true` 後，透過 Windows 內建 `secur32` / `ncrypt` / `crypt32` 完成客戶端憑證（`HostCertificate` + `HostPrivateKey`）TLS 1.2 交握與加密 `StopSession`，確保 iOS 設定 `TrustedHostAttached = true`，並自動偵測、清除手機端已重設信任之失效配對檔。
- **補齊 QuickTime（Valeria）重列舉後的組態 5 信任驗證**：發送 `(0x40, 0x52, 0x0000, 0x0002)` 切換並重新列舉至組態 5 後，先對組態 5 共存的 `usbmux` 介面執行快速 `StartSession` + TLS 驗證再擷取 `QuickTime` 影音介面。
- **修復 USB 2.0 封包分片重組、24 碼序號正規化與系統健檢誤判**：修正 `< 16384` 位元組分片與黏包串流解析、將新世代 iPhone/iPad 24 碼十六進位 USB 序號轉為標準 `8-16` 連字號 UDID，並修正診斷視窗將 `usbaapl64.sys` 誤判為 Apple 背景服務執行中的問題。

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

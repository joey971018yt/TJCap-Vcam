# TJCap-Vcam 接力文件

## 目前工作

[TJCap v3.2.2](https://github.com/joey971018yt/TJCap-Vcam/releases/tag/v3.2.2) 已整合正式簽章的 Companion v1.0.1。手機舊版和測試版需先解除安裝一次，ADB 與 iOS 不需 APK。此次 [標籤建置](https://github.com/joey971018yt/TJCap-Vcam/actions/runs/53145229114) 的來源為 `a07f424`，後續 main 同步 dist-win64、正式 APK 和接力文件。請從最新 main 繼續。

- Java AOA 測試、Rust 22 個測試、Clippy、Windows 整合 19 組及 Release 建置通過。已比對安裝程式壓縮資料、免安裝版與獨立 APK 的內容，確認正式憑證指紋與 versionCode 101。
- 仍需 Windows 安裝與解除安裝、實際手機授權、OBS、Discord、藍牙及長時間直播驗收。請見文件末段。
- v3.2.2 下載檔 SHA-256 如下。

```
ff4dd0a679c690d30d76ba3cee32254c792e609521c96ddfecdd9739dfabbccb  TJCap-Setup-v3.2.2.exe
7e6e512d301de36ca6bdc9babebf02a00f8ddfdb870336161fce21203516defd  TJCap-Portable-v3.2.2.zip
b18c7d38585739c44a2a11590b050d4dcbc859614b9254b628a64b46c4ca920c  TJCap-Companion-v1.0.1.apk
```

## 先前版本紀錄

[v3.2.1 正式版](https://github.com/joey971018yt/TJCap-Vcam/releases/tag/v3.2.1) 納入 `fix/capture-conflicts` 的修復。Windows 成品由 [GitHub Actions](https://github.com/joey971018yt/TJCap-Vcam/actions/runs/53106160849) 以 `b407a0e94e9f6ef3d10dcea2971c84e41eebba7d` 建置，後續提交只同步預編譯檔和接力文件。請從最新 main 繼續。下方 #82 的資訊屬於先前的 3.2.0 測試版，不能用來核對新版。

本版 Windows x64 MSVC、22 個 Rust 測試、Clippy、19 組整合測試與 Inno Setup 完成。已核對壓縮檔與可攜版程式資源版本，未在真實 Windows 桌面及手機上驗收。發行檔 SHA-256 如下。

```
c50f02e6f0007d5865b7d45644738ef75a152c2e6e03fc7a69978947e839a6de  TJCap-Companion-test.apk
bc9049949a5c3432c8ea5f5dfda93049ddaa956e354cad5ed05e137f25c2c72d  TJCap-Companion-v1.0.0.apk
6dca1c55c025697a6568a254032c719282c3d11b28f9f963c006ca81a6388e7f  TJCap-Portable-v3.2.1.zip
b32c30051ca62848458e6ad14d602d27d7cccf2ad2adc8015264598ca84c83fc  TJCap-Setup-v3.2.1.exe
```

| 位置 | 改動與理由 |
|---|---|
| `src/host/host_main.cpp` | Windows 先取得互斥鎖，再開共享記憶體、啟動 WASAPI。鎖建立失敗立即退出，避免第二程序關閉時把第一程序的心跳清零。模擬擷取也受保護。 |
| `src/common/shared_ipc.cpp` | 共享記憶體和事件只授權目前使用者 SID 與 SYSTEM。移除 Authenticated Users 和預設 DACL 回退。讀取者仍只要求讀取或等待權限。同帳號程序之間沒有額外隔離。 |
| `include/ios_vcam/shared_ipc.h` | 利用既有對齊空間保存音訊末端及視訊 PTS，不改音訊環形緩衝區位置。Android、iOS 都傳入音訊 PTS。讀取時估算下一個樣本相對最近畫面的時間，偏移超過 30 ms 時最多以 0.5% 調速。超過 250 ms、畫面超過 150 ms、沒有 PTS 或資料不足時跳過。這是校正門檻，實際輸出延遲尚待量測。 |
| `src/gui/gui_main.cpp`、`include/ios_vcam/adb_stream_session.h` | 預設使用智慧播放模式。Android 13+ 新增遊戲模式 `--media-audio-output`，只調整媒體策略。使用者明確選擇 `--mute-phone-audio-output` 才可接管通訊策略。Android 12 及以下停用 Guard。 |
| `src/android_server/com/tjcap/server/` | 不再強制將靜音改到 85%。保留既有偏好裝置，僅對空白偏好設定路由。守護程序經管線記錄實際設定的策略 ID，只清理仍指向 REMOTE_SUBMIX 的項目。隱藏 API 不可用時跳過。已重建 `runtime/tjcap-audio-guard.jar`。 |
| `src/usb/usb_aoa_session.cpp` | 檢查 START 回傳值及 24 bytes 長度。只對零傳輸逾時重試，最多三次。部分寫入須重連。沿用 v1 HELLO 作為手機就緒回覆，等待上限 60 秒。舊版 Companion 的 HELLO 較早送出，無法證明已正確套用設定。 |
| `companion-apk/app/src/main/java/com/tjcap/android/companion/` | 通知、USB、錄音、投影授權依序處理。通知拒絕可繼續。手機勾選、主機要求和錄音授權都允許才擷取。每次擷取使用獨立 Session，等待 START 最多 5 秒，建立虛擬畫面後才回 HELLO。音訊用單調時鐘，錄音器可重建兩次，失敗時保留畫面。停止時先關 USB，在背景等待影音工作結束再釋放編碼器。 |

## 重跑驗證

Linux 或 Windows 有 CMake 和 C++20 編譯器時，可用下列指令跑 C++ 備援核心。正式 Windows 組建另建目錄並使用預設 Rust 核心，參考 `.github/workflows/windows-msvc-build.yml`。

```sh
cmake -S . -B build-check -DTJCAP_USE_RUST_CORE=OFF
cmake --build build-check --target ios_vcam_tests --config Release
ctest --test-dir build-check -C Release --output-on-failure
```

純 Java 授權與封包測試不需要手機。以下指令適用於 Bash 和 JDK 11 以上。

```sh
D=$(mktemp -d)
javac -d "$D" companion-apk/app/src/main/java/com/tjcap/android/companion/AoaProtocol.java tests/AoaPolicyTest.java
java -cp "$D" com.tjcap.android.companion.AoaPolicyTest
```

### 歷史紀錄：Windows 3.2.0 測試版與驗證結果

[GitHub Actions 第 82 次建置](https://github.com/joey971018yt/TJCap-Vcam/actions/runs/53104605611) 成功，建置來源是 `5231f7f934e96ffbd893158e7c03dc9b1815b7a1`。Windows x64 MSVC Release 已完成連結，Windows 上的 Rust 22 個測試、Clippy 及 C++/Rust 整合 19 組測試都通過。MSVC C4244 警告來自測試資料填值（test_protocol_and_pipeline.cpp 第 2439 行，200U 和 90U 可容納於 uint8_t），未影響測試結果。Inno Setup 及免安裝版皆已產生，未發布正式版。後續僅新增驗證紀錄和獨立模擬測試。

[建置檔案](https://github.com/joey971018yt/TJCap-Vcam/actions/runs/53104605611/artifacts/18387935798) 有保存期限。下載後核對整包 SHA-256、ZIP CRC 和免安裝版主要 x64 PE 格式，並確認套件內的測試 APK、AudioGuard 和來源檔案一致。尚未在互動式 Windows 桌面執行安裝程式。舊版和本測試版同採 3.2.0 版號，請按以下 SHA-256 辨別。

| 檔案 | SHA-256 |
|---|---|
| tjcap-win64-packages 整包 | `8d558645acc275e60c81b80e147a09b1b9c4dd078255c8ef9324cc2b78c9c2b3` |
| TJCap-Setup-v3.2.0.exe | `aecd62583029e3d42dae7c1af84ff0c78841676219c2d84fca828fff07c7345e` |
| TJCap-Portable-v3.2.0.zip | `2ef61c424d9bb7bb9836bd3af92b9ea862b492cf33cefd95be5f0439e0a8c470` |
| TJCap-Companion-test.apk | `c50f02e6f0007d5865b7d45644738ef75a152c2e6e03fc7a69978947e839a6de` |

### 本機自動化驗證

- 在 Linux 上以 Rust 1.101.0 執行 22 個 Rust 測試、Clippy 全目標警告視為錯誤、離線 Release 靜態庫建置，全部成功。GCC 使用預設 Rust FFI 和純 C++ 備援兩條路徑，各通過 19 組測試。
- `tests/simulate_audio_drift.cpp` 可用 `g++ -std=c++20 -O2 -Iinclude tests/simulate_audio_drift.cpp -o /tmp/tjdrift && /tmp/tjdrift` 重跑。每個案例模擬 2 小時、每次 480 幀、初始緩衝 50 ms。時鐘誤差 ±150 ppm 時最大模型偏移 30.012 ms，0 ppm 時沒有誤調。模型未含 USB 抖動、解碼和播放硬體，不能推論實際音畫延遲。

本次環境以 GCC 直接編譯 C++ 備援核心，以 ECJ、Android 35 API 與 Build Tools 35 編譯手機端。Java 測試涵蓋 8 種音訊同意組合、錯誤標頭與截斷封包。測試 APK 通過 apksigner v2/v3 驗證。

## 打包與簽章

- `scripts/build_android_audio_guard.sh` 需要 JDK、ANDROID_JAR 和 D8_BIN。Windows 打包流程會從 runtime 複製 JAR，修改 Guard 後務必重建。
- `dist-win64/` 已同步 v3.2.2 Windows 成品。以後更新時請一起更新主機、GUI 和 DirectShow DLL。
- **Android Companion APK 永久正式簽章與自動化流程（已全面套用）**：
  - 已建立永久使用的 4096-bit RSA 正式簽章金鑰（alias：`tjcap_companion`，效期 10,000 天至 2054-05-19），公開憑證 SHA-256 指紋：`FD:CE:28:94:69:BF:01:2D:86:92:F7:68:49:35:35:F4:59:23:4D:10:11:ED:6C:1A:EC:31:4F:0D:CB:C0:5C:46`。
  - 私鑰與密碼已安全儲存於 GitHub Actions Repository Secrets（`TJCAP_ANDROID_KEYSTORE_BASE64`、`TJCAP_ANDROID_KEYSTORE_PASSWORD`、`TJCAP_ANDROID_KEY_ALIAS`、`TJCAP_ANDROID_KEY_PASSWORD`），且 `.gitignore` 已禁止提交任何 `*.jks` / `*.keystore` / `*.p12` / `*.pk8`。
  - `companion-apk/build_apk.sh` 已移除並永久禁止每次重建臨時金鑰；缺少簽章環境變數時立即報錯退出，並自動從 `AndroidManifest.xml` 讀取版號輸出至 `companion/TJCap-Companion-v<versionName>.apk` 且清理舊版 APK。
  - Companion 修復版已正式升級為 **`v1.0.1`**（`versionCode=101`、`versionName="1.0.1"`，`MainActivity` 動態顯示版本號），已移除 `companion/TJCap-Companion-v1.0.0.apk` 與 `testing/TJCap-Companion-test.apk`（不再並存測試版與正式版）。
  - `.github/workflows/windows-msvc-build.yml` 新增 `build-companion-apk` 工作（`ubuntu-latest`）：每次 push / tag / workflow_dispatch 自動執行 `AoaPolicyTest.java` 並以正式 Secrets 編譯簽章最新版 APK；`build-msvc-win64` 會自動下載該 APK 並同步封裝進 `release-msvc-win64/companion/`、`TJCap-Portable-*.zip`、`TJCap-Setup-*.exe` 與 GitHub Release 資產。
  - `src/gui/gui_main.cpp`、`src/driver_tool/driver_setup_main.cpp` 與 `installer/ios_usb_capture.iss` 已升級為動態解析 `companion/TJCap-Companion-v*.apk`（優先 `v1.0.1`），且安裝程式 `[InstallDelete]` 會自動移除舊版 `TJCap-Companion-v1.0.0.apk` 與 `TJCap-Companion-test.apk`。
  - **既有使用者升級說明**：由於原始 v1.0.0 臨時簽章金鑰未保存，已安裝 v1.0.0 的使用者升級至 v1.0.1 時需先解除安裝舊版一次；之後所有版本皆使用同一把永久正式金鑰，即可直接覆蓋更新。使用預設 **ADB 模式** 的使用者完全不受影響（不需安裝手機端 App）。
- 成功的 push 會觸發公開發行版的 Discord 去重檢查，只有 tag 建置才會發布 GitHub Release。

## Release 文案撰寫規則

每次發布更新（包含 GitHub Release 說明與更新日誌）時，**除了專業技術術語外，必須同時附上給一般大眾用戶閱讀的白話說明**，讓非技術背景的使用者也能一眼看懂這版帶來哪些改善與重點。

- **排版順序**：請將**白話說明放在技術／更新細節前面**。
- **建議結構**：
  1. **白話說明（給一般用戶）**：用生活化、淺顯易懂的語句說明這版修復了什麼問題、新增什麼功能、升級後有什麼實際好處，以及是否需要注意任何操作（例如重新授權或重裝）。
  2. **技術／更新細節（給進階用戶與開發者）**：保留完整的技術名詞、模組異動、通訊協定／簽章資訊、SHA-256 校驗值與驗證結果。
- 若僅修改文件並推送至 `main`，請在 commit message 加上 `[skip ci]`，避免觸發不必要的建置流程。

## 下一位 agent 的驗收順序

1. 在測試用 Windows 桌面檢查安裝版與免安裝版，先確認安裝、啟動、載入 DirectShow 及解除安裝，並確認「取得 APK」正確開啟 `companion\TJCap-Companion-v1.0.1.apk`。用一般、提升權限交叉執行 host 與 OBS、Discord。嘗試第二程序和 mock，確認第一程序的心跳、畫面及音訊不中斷。
2. Android 13–16 清除測試機的授權狀態，安裝新版 `TJCap-Companion-v1.0.1.apk`（若先前裝過 v1.0.0 需先解除安裝一次），分別拒絕通知、USB、錄音與投影。驗證純畫面沒有 PCM。反覆拔插、快速停啟及撤銷投影至少 20 次。若卡住，檢查 USB 寫入及工作執行緒退出。控制讀取最多等待 500 ms，影音執行緒仍須實際退出才會釋放編碼器。
3. 測試遊戲語音、Discord、藍牙耳機及原先靜音組合。檢查正常退出與拔線後路由。Android OEM 隱藏 API 和另一個程序同時變更相同路由仍需實測。
4. 以拍手或同步閃光音效量測 ADB、AOA 和 iOS 的初始及兩小時偏移，記錄 USB 速度、FPS、解碼器、輸出端與掉幀。目標 ±30 ms，尚無實測保證。必要時增加消費端偏移和緩衝深度的持續記錄。iOS 配對流程未改動。

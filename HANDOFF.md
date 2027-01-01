# TJCap-Vcam 接力文件

## 目前工作

從 `main` 的 `ed8f38ca7806a424ccec7a2693d8392814ae430e` 建立 `fix/capture-conflicts`。使用者要修復音訊、視訊、權限及重連衝突，並讓下一位 agent 知道進度。這次改的是原始碼和 AudioGuard 執行檔，尚未合併或發行。

先執行 `git status -sb` 和 `git diff --stat ed8f38c...HEAD`。若目前在 main，先查遠端修復分支，避免重做或覆蓋其他變更。以下列出本次決策和可驗證的行為。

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

本次 19 組 C++ 測試全數通過，包含插值後的左右聲道端點與下一次讀取位置。四個修改過的 Windows C++ 翻譯單元通過 Clang x86_64 Windows GNU 語法檢查，尚未連結 Windows 執行檔、跑 Rust 核心或實機測試。

本次環境以 GCC 直接編譯 C++ 備援核心，以 ECJ、Android 35 API 與 Build Tools 35 編譯手機端。Java 測試涵蓋 8 種音訊同意組合、錯誤標頭與截斷封包。測試 APK 通過 apksigner v2/v3 驗證。

## 打包與簽章

- `scripts/build_android_audio_guard.sh` 需要 JDK、ANDROID_JAR 和 D8_BIN。Windows 打包流程會從 runtime 複製 JAR，修改 Guard 後務必重建。
- `dist-win64/` 仍是舊版預編譯檔。要測試新行為，請從此分支建置主機、GUI 和 DirectShow DLL，三者一起更新。
- `companion/TJCap-Companion-v1.0.0.apk` 保留原版。另交付的 `TJCap-Companion-test.apk` 使用獨立測試簽章，不能直接覆蓋不同簽章的已安裝版本。建議用測試機。原 `companion-apk/build_apk.sh` 每次產生新金鑰並覆寫成品，正式更新前應接入原發行簽章、遞增版本並更新打包路徑。不得提交私鑰。
- Windows 工作流程直接複製 companion 目錄，未自動建置手機端。發布前先確認產物沒有混用舊版 APK。成功的 push 建置可能觸發 Discord 通知。

## 下一位 agent 的驗收順序

1. 在 Windows 執行預設 Rust + MSVC 建置和測試。用一般、提升權限交叉執行 host 與 OBS、Discord。嘗試第二程序和 mock，確認第一程序的心跳、畫面及音訊不中斷。
2. Android 13–16 清除測試機的授權狀態，分別拒絕通知、USB、錄音與投影。驗證純畫面沒有 PCM。反覆拔插、快速停啟及撤銷投影至少 20 次。若卡住，檢查 USB 寫入及工作執行緒退出。控制讀取最多等待 500 ms，影音執行緒仍須實際退出才會釋放編碼器。
3. 測試遊戲語音、Discord、藍牙耳機及原先靜音組合。檢查正常退出與拔線後路由。Android OEM 隱藏 API 和另一個程序同時變更相同路由仍需實測。
4. 以拍手或同步閃光音效量測 ADB、AOA 和 iOS 的初始及兩小時偏移，記錄 USB 速度、FPS、解碼器、輸出端與掉幀。目標 ±30 ms，尚無實測保證。必要時增加消費端偏移和緩衝深度的持續記錄。iOS 配對流程未改動。

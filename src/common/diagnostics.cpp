#include "ios_vcam/diagnostics.h"

#ifdef TJCAP_USE_RUST_CORE
#include "ios_vcam/tjcap_core_ffi.h"
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ios_vcam {

namespace {

const DiagCodeSpec kNoneSpec{
    DiagCode::None,
    DiagSeverity::Info,
    "TJCAP-OK",
    "系統運作正常",
    "未偵測到硬體、驅動或串流異常。",
    "無需額外操作。",
    false,
};

const DiagCodeSpec kSpecs[] = {
    {
        DiagCode::E101_MissingCoreFiles,
        DiagSeverity::Critical,
        "TJCAP-E101",
        "缺少核心執行檔、驅動或 ADB 元件",
        "程式目錄缺少必要檔案（如 ios_vcam_host.exe、ios_vcam_dshow.dll、libusb-1.0.dll、drivers\\libusb0.sys、runtime\\adb.exe 或 runtime\\tjcap-server.jar），常見於未完整解壓縮或遭防毒軟體隔離。",
        "1. 請將 Portable.zip 完整解壓縮至一般資料夾後再執行。\n"
        "2. 若遭防毒軟體誤判隔離，請將資料夾加入排除清單或改用 Setup.exe 安裝。",
        false,
    },
    {
        DiagCode::E102_MissingAppleService,
        DiagSeverity::Info,
        "TJCAP-E102",
        "未安裝 Apple 服務（已使用內建配對引擎）",
        "系統未安裝 iTunes 或 Apple 裝置服務；iOS 模式已改用內建 usbmux + lockdownd 配對引擎。",
        "1. 直接連接解鎖狀態的 iPhone / iPad 並點擊「開始擷取」，於手機上點選「信任」並輸入鎖屏密碼即可。\n"
        "2. 若日後安裝 iTunes / Apple 裝置，程式會自動切換為原廠服務共存模式。",
        false,
    },
    {
        DiagCode::E103_MissingMediaFoundation,
        DiagSeverity::Critical,
        "TJCAP-E103",
        "缺少 Windows Media Foundation H.264 解碼器",
        "找不到 mfplat.dll 或 msmpeg2vdec.dll，常見於 Windows 10/11 N 或 KN 版系統未安裝媒體功能套件。",
        "1. 開啟 Windows「設定 -> 系統 -> 選用功能 -> 新增選用功能」。\n"
        "2. 安裝「媒體功能套件 (Media Feature Pack)」並重新開機。",
        false,
    },
    {
        DiagCode::E104_DshowNotRegistered,
        DiagSeverity::Warning,
        "TJCAP-E104",
        "DirectShow 虛擬擷取卡尚未註冊或路徑變更",
        "尚未註冊虛擬擷取卡，或便攜版資料夾在註冊後曾搬移位置。",
        "1. 點擊「修復驅動」重新註冊目前路徑。\n"
        "2. 若 OBS 已開啟，請重新啟動 OBS 以載入 TJCap (Video) / (Audio)。",
        true,
    },
    {
        DiagCode::E105_AdbDaemonStartFailed,
        DiagSeverity::Error,
        "TJCAP-E105",
        "內建 ADB 服務啟動失敗或 5037 連接埠衝突",
        "無法啟動內建 runtime\\adb.exe 背景服務，常見於手機助手、Android 模擬器或其他投屏軟體佔用 TCP 5037 埠。",
        "1. 關閉背景的手機助手、模擬器或其他 ADB 工具。\n"
        "2. 點擊「修復驅動」重整服務後再啟動擷取。",
        true,
    },
    {
        DiagCode::E201_ZadigDriverConflict,
        DiagSeverity::Critical,
        "TJCAP-E201",
        "Apple 複合裝置驅動遭 Zadig 覆蓋",
        "父裝置原廠驅動被替換為 WinUSB 或 libusbK，導致無法進行配對與切換 QuickTime 組態。",
        "1. 開啟「裝置管理員」，對該 Apple / WinUSB 裝置按右鍵選「解除安裝裝置」，勾選移除驅動程式。\n"
        "2. 重新插拔手機恢復系統預設複合驅動後，點擊「修復驅動」掛載過濾層。",
        false,
    },
    {
        DiagCode::E202_UpperFilterMissing,
        DiagSeverity::Warning,
        "TJCAP-E202",
        "此裝置尚未掛載 libusb0 過濾層",
        "首次連接此台 iPhone / iPad 時，裝置節點尚未寫入或生效 UpperFilters=libusb0。",
        "1. 保持手機連接，點擊「修復驅動」或「開始擷取」完成掛載。\n"
        "2. 若仍無法開啟裝置，請重新插拔一次 USB 線。",
        true,
    },
    {
        DiagCode::E203_UsbOpenAccessDenied,
        DiagSeverity::Error,
        "TJCAP-E203",
        "開啟 USB 裝置遭拒 (LIBUSB_ERROR_ACCESS)",
        "Windows 拒絕開啟低階 USB 控制代碼，通常發生在剛掛載過濾驅動尚未重新插拔時。",
        "1. 拔下 USB 線等待 2 秒後重新插回。\n"
        "2. 若問題持續，點擊一次「修復驅動」重新整理裝置節點。",
        true,
    },
    {
        DiagCode::E204_UsbInterfaceBusy,
        DiagSeverity::Error,
        "TJCAP-E204",
        "USB 影音介面被佔用 (LIBUSB_ERROR_BUSY)",
        "其他有線投屏軟體、虛擬機或殘留的 ios_vcam_host.exe 正在佔用 USB 介面。",
        "1. 關閉其他手機投屏軟體或手機管理工具。\n"
        "2. 檢查工作管理員無殘留 ios_vcam_host.exe 後，重新插拔 USB 線再啟動。",
        false,
    },
    {
        DiagCode::E205_UsbDriverBlockedOrCodeError,
        DiagSeverity::Critical,
        "TJCAP-E205",
        "USB 過濾驅動遭系統核心隔離封鎖或 USB 節點異常",
        "裝置管理員回報 USB 錯誤碼（如 Code 10 / 19 / 39 / 43 / 52），常見於 Windows 11「記憶體完整性 (HVCI)」攔截過濾驅動、殘留舊版過濾層或線材壓降異常。",
        "1. 點擊「修復驅動」清理異常設定；iOS 若遭 HVCI 攔截，可至「Windows 安全性 -> 核心隔離」檢查記憶體完整性。\n"
        "2. 更換傳輸線並改插主機板後方原生 USB 接口，必要時重開機一次。",
        true,
    },
    {
        DiagCode::E206_AndroidUsbDebugMissing,
        DiagSeverity::Warning,
        "TJCAP-E206",
        "Android 尚未開啟「USB 偵錯」或缺少 WinUSB 介面",
        "已偵測到 Android USB 連線，但尚未暴露 ADB 介面；常見於手機未開啟「開發者選項 -> USB 偵錯」或 USB 用途僅設為充電。",
        "1. 至手機「設定 -> 關於手機」連點 7 下版本號碼開啟開發者選項，啟用「USB 偵錯」。\n"
        "2. 將 USB 用途切為「檔案傳輸 (MTP)」，或改用「USB AOA 備援模式 + Companion APK」。",
        false,
    },
    {
        DiagCode::E207_AdbVersionConflict,
        DiagSeverity::Warning,
        "TJCAP-E207",
        "系統內有其他舊版 ADB 伺服器衝突",
        "其他軟體啟動的 adb.exe 與內建版本不一致 (adb server version doesn't match)。",
        "1. 關閉其他投屏軟體、Android Studio 或模擬器。\n"
        "2. 重新點擊「開始擷取」，程式會自動重啟內建 ADB。",
        false,
    },
    {
        DiagCode::E208_AdbTunnelForwardFailed,
        DiagSeverity::Error,
        "TJCAP-E208",
        "建立 Android 本機轉發通道 (adb forward) 失敗",
        "無法建立 127.0.0.1 本機迴路轉發埠，可能遭防火牆攔截或線材瞬間斷開。",
        "1. 確認防毒或防火牆未封鎖 TJCap 與 runtime\\adb.exe 的 127.0.0.1 連線。\n"
        "2. 重新插拔 USB-C 線後再試一次。",
        false,
    },
    {
        DiagCode::E209_AndroidDeviceOffline,
        DiagSeverity::Error,
        "TJCAP-E209",
        "Android 裝置離線 (offline) 或忙碌中",
        "ADB 回報裝置狀態為 offline，常見於線材接觸不良、外接 Hub 供電不足或 USB 模式切換中。",
        "1. 拔除 USB-C 線等待 2 秒後改插主機板原生 USB 孔。\n"
        "2. 在手機「開發者選項」將「USB 偵錯」關閉再重新打開。",
        false,
    },
    {
        DiagCode::E301_IosNotTrustedOrLocked,
        DiagSeverity::Warning,
        "TJCAP-E301",
        "iOS 裝置尚未授權信任或處於鎖屏狀態",
        "尚未完成「信任這部電腦」配對、手機螢幕鎖定、曾點選「不信任」，或使用了純充電線。",
        "1. 解鎖手機螢幕，於彈出視窗點選「信任」並輸入鎖屏密碼。\n"
        "2. 若曾誤觸「不信任」，請重新插拔 USB 線再點「開始擷取」，並確認線材支援資料傳輸。",
        false,
    },
    {
        DiagCode::E302_SetConfigFailed,
        DiagSeverity::Error,
        "TJCAP-E302",
        "切換 USB QuickTime 組態失敗",
        "切換影音組態時遭匯流排拒絕，常見於過濾驅動未生效或外接 USB 集線器供電不足。",
        "1. 點擊「修復驅動」確認過濾層狀態。\n"
        "2. 改接主機板後方的原生 USB 接口並重插手機。",
        true,
    },
    {
        DiagCode::E303_HandshakeNoFrames,
        DiagSeverity::Warning,
        "TJCAP-E303",
        "影音通道已建立但逾時未收到畫面",
        "已完成握手但超過 8 秒未收到 H.264 影格，通常因手機鎖屏休眠、未授權錄製或當前 App 啟用 DRM 防錄影保護。",
        "1. 解鎖手機並滑動一下螢幕；Android AOA 模式請點擊手機端「開始螢幕錄製」。\n"
        "2. 若仍無畫面，點擊停止後重新插拔 USB 線再啟動。",
        false,
    },
    {
        DiagCode::E304_UsbTransferIoDrop,
        DiagSeverity::Error,
        "TJCAP-E304",
        "USB 傳輸中斷或頻寬溢位",
        "串流期間連線意外中斷 (IO / PIPE / EOF)，多因線材鬆動、前置 USB 孔壓降或 USB 2.0 頻寬不足。",
        "1. 檢查接頭是否鬆動，建議改插主機板後方原生 USB 接口。\n"
        "2. 使用 USB 2.0 線材時，可先將解析度上限調降至 1080p (1920p)。",
        false,
    },
    {
        DiagCode::E305_AndroidUsbDebugUnauthorized,
        DiagSeverity::Warning,
        "TJCAP-E305",
        "Android 尚未點擊「允許 USB 偵錯」授權 (unauthorized)",
        "已連通手機 ADB 介面，正在等待於手機螢幕點擊允許偵錯授權。",
        "1. 解鎖手機，勾選「一律允許透過這台電腦進行偵錯」並點選「允許」。\n"
        "2. 若未跳出視窗，請在開發者選項點「撤銷 USB 偵錯授權」後重插 USB 線。",
        false,
    },
    {
        DiagCode::E306_AndroidAgentStartFailed,
        DiagSeverity::Error,
        "TJCAP-E306",
        "啟動 Android 端編碼微服務 (app_process) 失敗",
        "推送 tjcap-server.jar 或啟動 app_process 被品牌權限限制攔截（如 OPPO / Realme 權限監控）。",
        "1. OPPO / OnePlus / Realme 用戶：請在開發者選項關閉「權限監控 (Disable permission monitoring)」。\n"
        "2. 確認手機剩餘儲存空間足夠，重插 USB 線後再試。",
        false,
    },
    {
        DiagCode::E401_DecoderInitFailed,
        DiagSeverity::Critical,
        "TJCAP-E401",
        "H.264 視訊解碼器初始化失敗",
        "D3D11VA 硬體解碼與系統軟體解碼皆無法建立，可能因顯卡驅動異常或缺少系統解碼元件。",
        "1. 嘗試關閉「GPU 硬體解碼 (D3D11VA)」改用 CPU 軟解測試。\n"
        "2. 更新顯示卡驅動；Windows N 版請確認已安裝 Media Feature Pack。",
        false,
    },
    {
        DiagCode::E402_GpuFallbackToSoftware,
        DiagSeverity::Warning,
        "TJCAP-E402",
        "GPU 硬解異常，已切換為 CPU 軟體解碼",
        "D3D11VA 發生驅動重置 (TDR) 或不支援目前組態，已自動改用 CPU 解碼維持輸出。",
        "1. 串流仍正常運作，可繼續使用。\n"
        "2. 若 CPU 解碼延遲超過 14ms，建議更新顯卡驅動或將解析度上限設為 1080p。",
        false,
    },
    {
        DiagCode::E403_HighDecodeLatency,
        DiagSeverity::Warning,
        "TJCAP-E403",
        "解碼管線延遲超過 16.7ms",
        "單張影格處理耗時偏高，可能影響 60fps 流暢度，常見於未開啟硬體解碼下輸出 2K+ 畫面。",
        "1. 確認已開啟「GPU 硬體解碼 (D3D11VA)」。\n"
        "2. 若硬體不支援加速，請將解析度上限改為 1080p 或 720p。",
        false,
    },
    {
        DiagCode::E501_AudioEndpointLost,
        DiagSeverity::Warning,
        "TJCAP-E501",
        "電腦端音訊監聽裝置已中斷（正在自動重連）",
        "耳機或音效裝置在中途拔除 (AUDCLNT_E_DEVICE_INVALIDATED)；OBS 內的 TJCap (Audio) 不受影響。",
        "1. 僅需 OBS 收音時可忽略此訊息。\n"
        "2. 選用「跟隨 Windows 預設播放裝置」時，插回耳機會自動恢復監聽。",
        false,
    },
    {
        DiagCode::E502_SharedMemInitFailed,
        DiagSeverity::Critical,
        "TJCAP-E502",
        "無法建立共享記憶體 (IosUsbVcamSharedMemV2)",
        "系統分頁檔虛擬記憶體不足，或有殘留行程佔用同名共享區段。",
        "1. 關閉佔用大量記憶體的程式，確認系統未停用虛擬記憶體分頁檔。\n"
        "2. 重新啟動 TJCap 與 OBS Studio。",
        false,
    },
    {
        DiagCode::E503_HostUnexpectedExit,
        DiagSeverity::Critical,
        "TJCAP-E503",
        "擷取背景程序 (ios_vcam_host.exe) 異常結束",
        "背景擷取程序在未手動停止的情況下回傳非零錯誤碼結束。",
        "1. 查看下方程序結束代碼與近期事件紀錄。\n"
        "2. 點擊「複製報告」或「GitHub 回報」提交脫敏診斷資訊。",
        false,
    },
    {
        DiagCode::E504_DeviceAudioUnsupported,
        DiagSeverity::Warning,
        "TJCAP-E504",
        "此 Android 裝置不支援免 Root 系統內錄，已維持純畫面輸出",
        "Android 免 Root 系統內錄需要 Android 11 (API 30) 以上；系統已自動維持純畫面流暢輸出。",
        "1. 視訊擷取不受影響，可繼續使用。\n"
        "2. 舊版 Android 8–10 如需收音，可改用 3.5mm 音源線接入電腦 Line-In。",
        false,
    },
};

const DiagCodeSpec kNoneSpecEn{
    DiagCode::None,
    DiagSeverity::Info,
    "TJCAP-OK",
    "System Operating Normally",
    "No hardware, driver, or streaming faults detected.",
    "No action required.",
    false,
};

const DiagCodeSpec kSpecsEn[] = {
    {
        DiagCode::E101_MissingCoreFiles,
        DiagSeverity::Critical,
        "TJCAP-E101",
        "Missing Core Executables, Driver, or ADB Files",
        "Required files are missing from the app folder (ios_vcam_host.exe, ios_vcam_dshow.dll, libusb-1.0.dll, drivers\\libusb0.sys, runtime\\adb.exe, or runtime\\tjcap-server.jar), usually from running inside a ZIP viewer or antivirus quarantine.",
        "1. Extract the entire Portable ZIP to a regular folder before launching.\n"
        "2. If quarantined by antivirus, add an exclusion or reinstall with Setup.exe.",
        false,
    },
    {
        DiagCode::E102_MissingAppleService,
        DiagSeverity::Info,
        "TJCAP-E102",
        "Apple Service Absent (Standalone Pairing Active)",
        "Neither iTunes nor Apple Devices is installed; iOS mode uses the built-in usbmux + lockdownd pairing engine.",
        "1. Connect an unlocked iPhone / iPad, click 'Start Capture', and tap 'Trust' on the device.\n"
        "2. If iTunes or Apple Devices is installed later, TJCap automatically switches to coexistence mode.",
        false,
    },
    {
        DiagCode::E103_MissingMediaFoundation,
        DiagSeverity::Critical,
        "TJCAP-E103",
        "Windows Media Foundation H.264 Decoder Missing",
        "mfplat.dll or msmpeg2vdec.dll was not found, typically on Windows 10/11 N or KN editions without Media Feature Pack.",
        "1. Open Windows Settings -> System -> Optional Features -> Add an optional feature.\n"
        "2. Install 'Media Feature Pack' and reboot.",
        false,
    },
    {
        DiagCode::E104_DshowNotRegistered,
        DiagSeverity::Warning,
        "TJCAP-E104",
        "DirectShow Virtual Capture Card Not Registered",
        "The DirectShow filter has not been registered yet, or the portable folder was moved after registration.",
        "1. Click 'Repair Driver' to register the current path.\n"
        "2. Restart OBS Studio if it is already open to see TJCap (Video) / (Audio).",
        true,
    },
    {
        DiagCode::E105_AdbDaemonStartFailed,
        DiagSeverity::Error,
        "TJCAP-E105",
        "Bundled ADB Daemon Failed or Port 5037 Conflict",
        "Unable to start bundled runtime\\adb.exe, often because a phone manager or emulator holds TCP port 5037.",
        "1. Close background Android emulators, phone managers, or other ADB tools.\n"
        "2. Click 'Repair Driver' to refresh services, then start capture again.",
        true,
    },
    {
        DiagCode::E201_ZadigDriverConflict,
        DiagSeverity::Critical,
        "TJCAP-E201",
        "Apple Composite Driver Replaced by Zadig",
        "WinUSB or libusbK replaced the stock USB Composite driver on the parent device, preventing pairing and QuickTime mode switching.",
        "1. In Device Manager, right-click the Apple / WinUSB device -> Uninstall device (check 'Attempt to remove the driver').\n"
        "2. Replug the device to restore the stock composite driver, then click 'Repair Driver'.",
        false,
    },
    {
        DiagCode::E202_UpperFilterMissing,
        DiagSeverity::Warning,
        "TJCAP-E202",
        "libusb0 Filter Not Attached to Device",
        "UpperFilters=libusb0 has not been configured or activated on this iOS device node yet.",
        "1. Keep the device connected and click 'Repair Driver' or 'Start Capture'.\n"
        "2. Replug the USB cable once if the device still cannot be opened.",
        true,
    },
    {
        DiagCode::E203_UsbOpenAccessDenied,
        DiagSeverity::Error,
        "TJCAP-E203",
        "USB Device Access Denied (LIBUSB_ERROR_ACCESS)",
        "Windows denied opening a USB handle, commonly when the device needs a replug after attaching the filter driver.",
        "1. Unplug the USB cable, wait 2 seconds, and reconnect.\n"
        "2. Click 'Repair Driver' if the error persists.",
        true,
    },
    {
        DiagCode::E204_UsbInterfaceBusy,
        DiagSeverity::Error,
        "TJCAP-E204",
        "USB Media Interface Busy (LIBUSB_ERROR_BUSY)",
        "Another mirroring app, VM USB passthrough, or leftover ios_vcam_host.exe holds the USB interface.",
        "1. Close other wired mirroring or phone management apps.\n"
        "2. End any leftover ios_vcam_host.exe in Task Manager, replug USB, and start again.",
        false,
    },
    {
        DiagCode::E205_UsbDriverBlockedOrCodeError,
        DiagSeverity::Critical,
        "TJCAP-E205",
        "USB Filter Blocked by HVCI or USB Node Fault",
        "Device Manager reported a PnP error (Code 10 / 19 / 39 / 43 / 52), typically due to Windows 11 Memory Integrity (HVCI), stale filters, or cable voltage drop.",
        "1. Click 'Repair Driver' to clean stale filters; for iOS, check Windows Security -> Core Isolation -> Memory Integrity.\n"
        "2. Try a rear motherboard USB port and another data cable, then reboot if needed.",
        true,
    },
    {
        DiagCode::E206_AndroidUsbDebugMissing,
        DiagSeverity::Warning,
        "TJCAP-E206",
        "Android USB Debugging Disabled or WinUSB Interface Missing",
        "An Android USB device is connected, but no ADB interface is exposed (USB Debugging off or charge-only mode).",
        "1. Enable Developer Options -> USB Debugging on your Android device.\n"
        "2. Set USB mode to File Transfer (MTP), or switch to USB AOA + Companion APK mode.",
        false,
    },
    {
        DiagCode::E207_AdbVersionConflict,
        DiagSeverity::Warning,
        "TJCAP-E207",
        "External ADB Server Version Conflict",
        "Another app's adb.exe version differs from TJCap's bundled ADB (adb server version doesn't match).",
        "1. Close Android Studio, emulators, or other mirroring tools.\n"
        "2. Click 'Start Capture' again to restart a clean bundled ADB daemon.",
        false,
    },
    {
        DiagCode::E208_AdbTunnelForwardFailed,
        DiagSeverity::Error,
        "TJCAP-E208",
        "Android Local Tunnel Forward (adb forward) Failed",
        "Unable to bind 127.0.0.1 loopback forward port, possibly blocked by firewall or cable disconnect.",
        "1. Allow TJCap and runtime\\adb.exe on local 127.0.0.1 in your firewall/antivirus.\n"
        "2. Replug the USB-C cable and retry.",
        false,
    },
    {
        DiagCode::E209_AndroidDeviceOffline,
        DiagSeverity::Error,
        "TJCAP-E209",
        "Android Device Offline or Busy",
        "ADB reports the device as offline, typically due to a loose USB-C cable, underpowered hub, or USB mode switch.",
        "1. Unplug the USB-C cable for 2 seconds and connect directly to a rear motherboard USB port.\n"
        "2. Toggle USB Debugging off and back on in Developer Options.",
        false,
    },
    {
        DiagCode::E301_IosNotTrustedOrLocked,
        DiagSeverity::Warning,
        "TJCAP-E301",
        "iOS Device Locked or Not Trusted",
        "Pairing is incomplete, the screen is locked, 'Don't Trust' was tapped, or a charge-only cable is in use.",
        "1. Unlock your iPhone / iPad and tap 'Trust' + enter your passcode when prompted.\n"
        "2. If 'Don't Trust' was tapped, replug the cable, click 'Start Capture', and verify the cable supports data.",
        false,
    },
    {
        DiagCode::E302_SetConfigFailed,
        DiagSeverity::Error,
        "TJCAP-E302",
        "Failed to Set QuickTime USB Configuration",
        "Switching to the media USB configuration failed, often due to filter state or an underpowered USB hub.",
        "1. Click 'Repair Driver' to verify the filter setup.\n"
        "2. Use a direct rear motherboard USB port instead of an unpowered hub.",
        true,
    },
    {
        DiagCode::E303_HandshakeNoFrames,
        DiagSeverity::Warning,
        "TJCAP-E303",
        "Timed Out Waiting for Video Frames",
        "Handshake succeeded, but no H.264 frames arrived within 8 seconds (screen locked, recording not approved, or DRM FLAG_SECURE app).",
        "1. Unlock the phone and swipe the screen; for Android AOA, tap 'Start Screen Capture' on the phone.\n"
        "2. If still blank, stop capture, replug the USB cable, and start again.",
        false,
    },
    {
        DiagCode::E304_UsbTransferIoDrop,
        DiagSeverity::Error,
        "TJCAP-E304",
        "USB Transfer Interrupted Mid-Stream",
        "Stream transfer ended unexpectedly (IO / PIPE / EOF), typically caused by a loose connector, front-panel voltage drop, or USB 2.0 bandwidth saturation.",
        "1. Check the cable connection and prefer a rear motherboard USB port.\n"
        "2. Lower the resolution cap to 1080p (1920p) when using USB 2.0 cables.",
        false,
    },
    {
        DiagCode::E305_AndroidUsbDebugUnauthorized,
        DiagSeverity::Warning,
        "TJCAP-E305",
        "Android USB Debugging Not Authorized (unauthorized)",
        "ADB is connected and waiting for you to accept the 'Allow USB debugging' prompt on the phone.",
        "1. Unlock the Android device, check 'Always allow from this computer', and tap Allow.\n"
        "2. If no prompt appears, tap 'Revoke USB debugging authorizations' in Developer Options and replug.",
        false,
    },
    {
        DiagCode::E306_AndroidAgentStartFailed,
        DiagSeverity::Error,
        "TJCAP-E306",
        "Failed to Start Android Capture Server (app_process)",
        "Pushing tjcap-server.jar or running app_process was blocked by vendor security settings (e.g., OPPO/Realme permission monitoring).",
        "1. On OPPO / OnePlus / Realme, enable 'Disable permission monitoring' in Developer Options.\n"
        "2. Check free storage on the phone, replug USB, and retry.",
        false,
    },
    {
        DiagCode::E401_DecoderInitFailed,
        DiagSeverity::Critical,
        "TJCAP-E401",
        "H.264 Decoder Initialization Failed",
        "Both D3D11VA hardware decode and CPU software decode failed to initialize.",
        "1. Turn off 'GPU Hardware Decode (D3D11VA)' to test software decoding.\n"
        "2. Update your GPU driver; on Windows N editions, install Media Feature Pack.",
        false,
    },
    {
        DiagCode::E402_GpuFallbackToSoftware,
        DiagSeverity::Warning,
        "TJCAP-E402",
        "GPU Decode Error — Switched to CPU Decode",
        "D3D11VA encountered a driver reset (TDR) or unsupported state; CPU software decode took over automatically.",
        "1. Capture remains active with no action required.\n"
        "2. Update your GPU driver or cap resolution at 1080p if CPU latency exceeds 14ms.",
        false,
    },
    {
        DiagCode::E403_HighDecodeLatency,
        DiagSeverity::Warning,
        "TJCAP-E403",
        "Decode Latency Exceeds 16.7ms Budget",
        "Frame decode and scaling time is high for 60fps, usually when decoding 2K+ on CPU.",
        "1. Enable 'GPU Hardware Decode (D3D11VA)'.\n"
        "2. Select 1080p or 720p on systems without hardware H.264 decode.",
        false,
    },
    {
        DiagCode::E501_AudioEndpointLost,
        DiagSeverity::Warning,
        "TJCAP-E501",
        "PC Audio Monitoring Device Disconnected (Reconnecting)",
        "The playback device disconnected mid-stream (AUDCLNT_E_DEVICE_INVALIDATED). OBS 'TJCap (Audio)' is unaffected.",
        "1. Ignore this notice if you only capture audio in OBS.\n"
        "2. When using 'Follow Windows Default', audio resumes automatically once headphones reconnect.",
        false,
    },
    {
        DiagCode::E502_SharedMemInitFailed,
        DiagSeverity::Critical,
        "TJCAP-E502",
        "Shared Memory Allocation Failed (IosUsbVcamSharedMemV2)",
        "Insufficient Windows commit memory (pagefile) or a stale elevated process holding the section.",
        "1. Close memory-heavy applications and ensure the Windows pagefile is enabled.\n"
        "2. Restart TJCap and OBS Studio.",
        false,
    },
    {
        DiagCode::E503_HostUnexpectedExit,
        DiagSeverity::Critical,
        "TJCAP-E503",
        "Capture Process (ios_vcam_host.exe) Exited Unexpectedly",
        "The background capture process exited with a non-zero code without a stop request.",
        "1. Check the exit code details and recent events below.\n"
        "2. Click 'Copy Report' or 'Report on GitHub' to submit the redacted log.",
        false,
    },
    {
        DiagCode::E504_DeviceAudioUnsupported,
        DiagSeverity::Warning,
        "TJCAP-E504",
        "Android Internal Audio Unsupported — Video-Only Active",
        "Rootless internal audio capture requires Android 11 (API 30) or later; video capture continues normally.",
        "1. Video streaming is unaffected.\n"
        "2. For Android 8-10 devices, use a 3.5mm audio cable to PC Line-In if audio is needed.",
        false,
    },
};

#ifndef TJCAP_USE_RUST_CORE
std::string ToLowerCopy(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

const char* SeverityTag(DiagSeverity sev) {
    switch (sev) {
        case DiagSeverity::Info:
            return "INFO";
        case DiagSeverity::Warning:
            return "WARN";
        case DiagSeverity::Critical:
            return "CRIT";
        case DiagSeverity::Error:
        default:
            return "ERR";
    }
}

DiagSeverity ParseSeverityTag(std::string_view sv) {
    if (sv == "INFO") return DiagSeverity::Info;
    if (sv == "WARN") return DiagSeverity::Warning;
    if (sv == "CRIT") return DiagSeverity::Critical;
    return DiagSeverity::Error;
}

std::string UrlEncodeRfc3986(std::string_view input) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 2);
    for (unsigned char c : input) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[(c >> 4) & 0x0F]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

bool IsHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}
#endif  // !TJCAP_USE_RUST_CORE

}  // namespace

const DiagCodeSpec& LookupDiagSpec(DiagCode code, AppLanguage lang) {
    if (lang == AppLanguage::EnUS) {
        for (const auto& s : kSpecsEn) {
            if (s.code == code) {
                return s;
            }
        }
        return kNoneSpecEn;
    }
    for (const auto& s : kSpecs) {
        if (s.code == code) {
            return s;
        }
    }
    return kNoneSpec;
}

#ifdef TJCAP_USE_RUST_CORE

namespace {

void DiagCopyStringSink(void* ctx, const uint8_t* ptr, size_t len) {
    auto* out = static_cast<std::string*>(ctx);
    if (out && ptr && len > 0) {
        out->assign(reinterpret_cast<const char*>(ptr), len);
    }
}

}  // namespace

DiagCode ParseDiagCodeToken(std::string_view token) {
    return static_cast<DiagCode>(
        tjcap_rs_diag_parse_code_token(reinterpret_cast<const uint8_t*>(token.data()), token.size()));
}

DiagCode ClassifyUsbOrTransportError(std::string_view raw_err) {
    return static_cast<DiagCode>(
        tjcap_rs_diag_classify_error(reinterpret_cast<const uint8_t*>(raw_err.data()), raw_err.size()));
}

std::string FormatHostDiagLine(DiagCode code, DiagSeverity sev, std::string_view detail_utf8) {
    std::string out;
    tjcap_rs_diag_format_host_line(
        static_cast<uint16_t>(code),
        static_cast<uint8_t>(sev),
        reinterpret_cast<const uint8_t*>(detail_utf8.data()),
        detail_utf8.size(),
        &out,
        &DiagCopyStringSink);
    return out;
}

bool ParseHostDiagLine(std::string_view line_utf8, ParsedDiagEvent& out_event) {
    uint16_t code = 0;
    uint8_t sev = 0;
    std::string detail;
    if (tjcap_rs_diag_parse_host_line(
            reinterpret_cast<const uint8_t*>(line_utf8.data()),
            line_utf8.size(),
            &code,
            &sev,
            &detail,
            &DiagCopyStringSink) == 0) {
        return false;
    }
    out_event.code = static_cast<DiagCode>(code);
    out_event.severity = static_cast<DiagSeverity>(sev);
    out_event.detail_utf8 = std::move(detail);
    return true;
}

std::string FormatHostStageLine(uint8_t stage_num, StageTraceState state, std::string_view detail_utf8) {
    std::string out;
    tjcap_rs_diag_format_stage_line(
        stage_num,
        static_cast<uint8_t>(state),
        reinterpret_cast<const uint8_t*>(detail_utf8.data()),
        detail_utf8.size(),
        &out,
        &DiagCopyStringSink);
    return out;
}

PipelineTraceAnalysis AnalyzeLogIntoPipelineTrace(std::string_view log_utf8) {
    PipelineTraceAnalysis tr;
    TjCapRsPipelineTrace* rs = tjcap_rs_diag_analyze_trace(
        reinterpret_cast<const uint8_t*>(log_utf8.data()), log_utf8.size());
    if (!rs) {
        return tr;
    }
    uint8_t has_session = 0;
    int32_t failed = 0, waiting = 0, last_passed = 0, attempts = 0, prior_failed = 0, prior_furthest = 0;
    const uint8_t* prior_ptr = nullptr;
    size_t prior_len = 0;
    tjcap_rs_diag_trace_get_summary(
        rs,
        &has_session,
        &failed,
        &waiting,
        &last_passed,
        &attempts,
        &prior_failed,
        &prior_furthest,
        &prior_ptr,
        &prior_len);
    tr.has_session = (has_session != 0);
    tr.failed_stage = static_cast<int>(failed);
    tr.waiting_stage = static_cast<int>(waiting);
    tr.last_passed_stage = static_cast<int>(last_passed);
    tr.attempt_count = static_cast<int>(attempts);
    tr.prior_failed_stage = static_cast<int>(prior_failed);
    tr.prior_furthest_stage = static_cast<int>(prior_furthest);
    if (prior_ptr && prior_len > 0) {
        tr.prior_fail_detail_utf8.assign(reinterpret_cast<const char*>(prior_ptr), prior_len);
    }
    for (size_t i = 0; i < kPipelineStageCount; ++i) {
        uint8_t snum = 0;
        uint8_t st = 0;
        const uint8_t* dptr = nullptr;
        size_t dlen = 0;
        if (tjcap_rs_diag_trace_get_stage(rs, i, &snum, &st, &dptr, &dlen) != 0) {
            tr.stages[i].stage_num = snum;
            tr.stages[i].state = static_cast<StageTraceState>(st);
            if (dptr && dlen > 0) {
                tr.stages[i].detail_utf8.assign(reinterpret_cast<const char*>(dptr), dlen);
            }
        }
    }
    tjcap_rs_diag_trace_free(rs);
    return tr;
}

std::string FormatPipelineTraceReport(const PipelineTraceAnalysis& trace, AppLanguage lang) {
    std::string out;
    TjCapRsPipelineTrace* rs = tjcap_rs_diag_trace_new();
    if (!rs) {
        return out;
    }
    tjcap_rs_diag_trace_set_summary(
        rs,
        trace.has_session ? 1U : 0U,
        static_cast<int32_t>(trace.failed_stage),
        static_cast<int32_t>(trace.waiting_stage),
        static_cast<int32_t>(trace.last_passed_stage),
        static_cast<int32_t>(trace.attempt_count),
        static_cast<int32_t>(trace.prior_failed_stage),
        static_cast<int32_t>(trace.prior_furthest_stage),
        reinterpret_cast<const uint8_t*>(trace.prior_fail_detail_utf8.data()),
        trace.prior_fail_detail_utf8.size());
    for (size_t i = 0; i < kPipelineStageCount; ++i) {
        tjcap_rs_diag_trace_set_stage(
            rs,
            i,
            trace.stages[i].stage_num,
            static_cast<uint8_t>(trace.stages[i].state),
            reinterpret_cast<const uint8_t*>(trace.stages[i].detail_utf8.data()),
            trace.stages[i].detail_utf8.size());
    }
    tjcap_rs_diag_format_trace_report(rs, (lang == AppLanguage::EnUS) ? 1U : 0U, &out, &DiagCopyStringSink);
    tjcap_rs_diag_trace_free(rs);
    return out;
}

std::string DescribeProcessExitCode(uint32_t exit_code, AppLanguage lang) {
    std::string out;
    tjcap_rs_diag_describe_exit_code(exit_code, (lang == AppLanguage::EnUS) ? 1U : 0U, &out, &DiagCopyStringSink);
    return out;
}

std::string RedactSensitiveReportText(std::string_view raw_utf8) {
    std::string out;
    tjcap_rs_diag_redact_text(
        reinterpret_cast<const uint8_t*>(raw_utf8.data()), raw_utf8.size(), &out, &DiagCopyStringSink);
    return out;
}

std::string BuildGitHubNewIssueUrl(
    std::string_view owner,
    std::string_view repo,
    std::string_view app_version,
    DiagCode primary_code,
    std::string_view short_summary_utf8,
    AppLanguage lang) {
    const auto& spec = LookupDiagSpec(primary_code, lang);
    const std::string_view code_sv(spec.code_str ? spec.code_str : "TJCAP-OK");
    const std::string_view title_sv(spec.title_utf8 ? spec.title_utf8 : "");
    std::string out;
    tjcap_rs_diag_build_issue_url(
        reinterpret_cast<const uint8_t*>(owner.data()),
        owner.size(),
        reinterpret_cast<const uint8_t*>(repo.data()),
        repo.size(),
        reinterpret_cast<const uint8_t*>(app_version.data()),
        app_version.size(),
        static_cast<uint16_t>(primary_code),
        reinterpret_cast<const uint8_t*>(code_sv.data()),
        code_sv.size(),
        reinterpret_cast<const uint8_t*>(title_sv.data()),
        title_sv.size(),
        reinterpret_cast<const uint8_t*>(short_summary_utf8.data()),
        short_summary_utf8.size(),
        (lang == AppLanguage::EnUS) ? 1U : 0U,
        &out,
        &DiagCopyStringSink);
    return out;
}

#else  // !TJCAP_USE_RUST_CORE

DiagCode ParseDiagCodeToken(std::string_view token) {
    if (token.rfind("TJCAP-", 0) == 0 || token.rfind("JCAST-", 0) == 0) {
        token.remove_prefix(6);
    }
    if (token.size() >= 4 && (token[0] == 'E' || token[0] == 'e')) {
        int num = std::atoi(std::string(token.substr(1)).c_str());
        for (const auto& s : kSpecs) {
            if (static_cast<int>(s.code) == num) {
                return s.code;
            }
        }
    }
    return DiagCode::None;
}

DiagCode ClassifyUsbOrTransportError(std::string_view raw_err) {
    std::string low = ToLowerCopy(raw_err);
    if ((low.find("libusb-1.0.dll") != std::string::npos || low.find("libusb0.dll") != std::string::npos ||
         low.find("adb.exe") != std::string::npos || low.find("tjcap-server.jar") != std::string::npos) &&
        (low.find("missing") != std::string::npos || low.find("not found") != std::string::npos ||
         low.find("failed to load") != std::string::npos || low.find("unable to load") != std::string::npos)) {
        return DiagCode::E101_MissingCoreFiles;
    }
    if (low.find("server version") != std::string::npos && low.find("doesn't match") != std::string::npos) {
        return DiagCode::E207_AdbVersionConflict;
    }
    if (low.find("cannot bind") != std::string::npos || low.find("5037") != std::string::npos ||
        low.find("failed to start daemon") != std::string::npos ||
        low.find("failed to start adb daemon") != std::string::npos) {
        return DiagCode::E105_AdbDaemonStartFailed;
    }
    if (low.find("unauthorized") != std::string::npos || low.find("allow usb debugging") != std::string::npos) {
        return DiagCode::E305_AndroidUsbDebugUnauthorized;
    }
    if (low.find("offline") != std::string::npos || low.find("device busy") != std::string::npos) {
        return DiagCode::E209_AndroidDeviceOffline;
    }
    if (low.find("hvci") != std::string::npos || low.find("memory integrity") != std::string::npos ||
        low.find("rollback") != std::string::npos || low.find("cm_prob") != std::string::npos ||
        low.find("code 19") != std::string::npos || low.find("code 39") != std::string::npos ||
        low.find("code 43") != std::string::npos || low.find("code 52") != std::string::npos ||
        low.find("not_supported") != std::string::npos ||
        low.find("code -12") != std::string::npos || low.find("(-12)") != std::string::npos) {
        return DiagCode::E205_UsbDriverBlockedOrCodeError;
    }
    if (low.find("busy") != std::string::npos || low.find("code -6") != std::string::npos ||
        low.find("(-6)") != std::string::npos) {
        return DiagCode::E204_UsbInterfaceBusy;
    }
    if (low.find("set_configuration") != std::string::npos) {
        return DiagCode::E302_SetConfigFailed;
    }
    if (low.find("forward") != std::string::npos && low.find("fail") != std::string::npos) {
        return DiagCode::E208_AdbTunnelForwardFailed;
    }
    if (low.find("app_process") != std::string::npos || low.find("permission monitoring") != std::string::npos ||
        low.find("securityexception") != std::string::npos ||
        (low.find("push") != std::string::npos && low.find("tjcap-server") != std::string::npos)) {
        return DiagCode::E306_AndroidAgentStartFailed;
    }
    if (low.find("claim aoa") != std::string::npos || low.find("no usb debugging") != std::string::npos ||
        low.find("no permissions") != std::string::npos ||
        (low.find("usb debugging") != std::string::npos &&
         (low.find("disabled") != std::string::npos || low.find("not enabled") != std::string::npos ||
          low.find("missing") != std::string::npos)) ||
        (low.find("android") != std::string::npos && low.find("usb driver") != std::string::npos)) {
        return DiagCode::E206_AndroidUsbDebugMissing;
    }
    if (low.find("entity not found") != std::string::npos ||
        low.find("libusb_error_not_found") != std::string::npos ||
        low.find("filter device was not exposed") != std::string::npos ||
        (low.find("libusb_open") != std::string::npos &&
         (low.find("code -5") != std::string::npos || low.find("(-5)") != std::string::npos))) {
        return DiagCode::E202_UpperFilterMissing;
    }
    if (low.find("libusb_open") != std::string::npos || low.find("usb_open failed") != std::string::npos ||
        low.find("access") != std::string::npos ||
        low.find("code -3") != std::string::npos || low.find("(-3)") != std::string::npos) {
        return DiagCode::E203_UsbOpenAccessDenied;
    }
    if (low.find("userdeniedpairing") != std::string::npos || low.find("don't trust") != std::string::npos ||
        low.find("passwordprotected") != std::string::npos || low.find("trust this computer") != std::string::npos ||
        low.find("lockdownd") != std::string::npos || low.find("usbmux") != std::string::npos ||
        low.find("standalone pairing") != std::string::npos) {
        return DiagCode::E301_IosNotTrustedOrLocked;
    }
    if (low.find("subclass 0x2a") != std::string::npos || low.find("re-enumeration") != std::string::npos) {
        return DiagCode::E301_IosNotTrustedOrLocked;
    }
    if (low.find("bulk in") != std::string::npos || low.find("overflow") != std::string::npos ||
        low.find("pipe") != std::string::npos || low.find("libusb_error_io") != std::string::npos ||
        low.find("socket closed") != std::string::npos || low.find("connection reset") != std::string::npos ||
        low.find("recv failed") != std::string::npos || low.find("eof") != std::string::npos ||
        low.find("disconnected") != std::string::npos ||
        low.find("(-1)") != std::string::npos || low.find("(-4)") != std::string::npos ||
        low.find("(-8)") != std::string::npos || low.find("(-9)") != std::string::npos) {
        return DiagCode::E304_UsbTransferIoDrop;
    }
    return DiagCode::None;
}

std::string FormatHostDiagLine(DiagCode code, DiagSeverity sev, std::string_view detail_utf8) {
    const auto& spec = LookupDiagSpec(code);
    const char* short_code = spec.code_str;
    if (std::strncmp(short_code, "TJCAP-", 6) == 0 || std::strncmp(short_code, "JCAST-", 6) == 0) {
        short_code += 6;
    }
    std::string out = "[TJCAP-DIAG|";
    out += short_code;
    out += "|";
    out += SeverityTag(sev);
    out += "] ";
    out.append(detail_utf8.data(), detail_utf8.size());
    return out;
}

bool ParseHostDiagLine(std::string_view line_utf8, ParsedDiagEvent& out_event) {
    constexpr std::string_view kPrefix = "[TJCAP-DIAG|";
    constexpr std::string_view kLegacyPrefix = "[JCAST-DIAG|";
    size_t prefix_len = 0;
    if (line_utf8.rfind(kPrefix, 0) == 0) {
        prefix_len = kPrefix.size();
    } else if (line_utf8.rfind(kLegacyPrefix, 0) == 0) {
        prefix_len = kLegacyPrefix.size();
    } else {
        return false;
    }
    size_t close_br = line_utf8.find(']', prefix_len);
    if (close_br == std::string_view::npos) {
        return false;
    }
    std::string_view header = line_utf8.substr(prefix_len, close_br - prefix_len);
    size_t pipe_pos = header.find('|');
    if (pipe_pos == std::string_view::npos) {
        return false;
    }
    std::string_view code_tok = header.substr(0, pipe_pos);
    std::string_view sev_tok = header.substr(pipe_pos + 1);

    DiagCode code = ParseDiagCodeToken(code_tok);
    if (code == DiagCode::None) {
        return false;
    }

    size_t msg_start = close_br + 1;
    while (msg_start < line_utf8.size() && line_utf8[msg_start] == ' ') {
        ++msg_start;
    }

    out_event.code = code;
    out_event.severity = ParseSeverityTag(sev_tok);
    out_event.detail_utf8.assign(line_utf8.substr(msg_start));
    return true;
}

namespace {

struct StageLabelPair {
    const char* zh;
    const char* en;
};

constexpr StageLabelPair kStageLabels[kPipelineStageCount] = {
    {"S01 USB 裝置列舉與過濾槽位", "S01 USB Enumeration & Filter Slot"},
    {"S02 開啟代碼與即時描述子  ", "S02 Handle Open & Live Descriptors"},
    {"S03 初始 USBMux 與 TCP 連線", "S03 Initial USBMux & TCP:62078"},
    {"S04 裝置機型與 TLS 信任驗證", "S04 Device Meta & TLS Trust Verify"},
    {"S05 發送 0x52 與重列舉追蹤", "S05 Valeria 0x52 & Re-enumeration"},
    {"S06 切換 QuickTime 組態 #5 ", "S06 Select QuickTime Config #5"},
    {"S07 組態 #5 獨立信任常駐  ", "S07 Config #5 USBMux Keepalive"},
    {"S08 認領 0x2A 與非同步佇列", "S08 Claim 0x2A & Async URB Ring"},
    {"S09 QuickTime 握手 1/4 PING", "S09 QuickTime 1/4 PING"},
    {"S10 QuickTime 握手 2/4 CWPA", "S10 QuickTime 2/4 CWPA (HPD1/HPA1)"},
    {"S11 QuickTime 握手 3-4 CVRP", "S11 QuickTime 3-4/4 AFMT & CVRP"},
    {"S12 視訊封包 FEED 與解碼輸出", "S12 Video FEED & H.264 NV12 Decode"},
};

const char* StageStateTag(StageTraceState st) {
    switch (st) {
        case StageTraceState::Waiting:
            return "WAIT";
        case StageTraceState::Passed:
            return "PASS";
        case StageTraceState::Skipped:
            return "SKIP";
        case StageTraceState::Failed:
            return "FAIL";
        default:
            return "----";
    }
}

StageTraceState ParseStageStateToken(std::string_view tok) {
    if (tok == "PASS") return StageTraceState::Passed;
    if (tok == "WAIT") return StageTraceState::Waiting;
    if (tok == "SKIP") return StageTraceState::Skipped;
    if (tok == "FAIL") return StageTraceState::Failed;
    return StageTraceState::NotReached;
}

void ResetPipelineStages(PipelineTraceAnalysis& tr) {
    tr.failed_stage = 0;
    tr.waiting_stage = 0;
    tr.last_passed_stage = 0;
    for (size_t i = 0; i < kPipelineStageCount; ++i) {
        tr.stages[i].stage_num = static_cast<uint8_t>(i + 1U);
        tr.stages[i].state = StageTraceState::NotReached;
        tr.stages[i].detail_utf8.clear();
    }
}

}  // namespace

std::string FormatHostStageLine(uint8_t stage_num, StageTraceState state, std::string_view detail_utf8) {
    if (stage_num < 1U || stage_num > kPipelineStageCount) {
        stage_num = 1U;
    }
    char prefix[32] = {0};
    std::snprintf(prefix, sizeof(prefix), "[Stage S%02u|%s] ", static_cast<unsigned>(stage_num), StageStateTag(state));
    std::string out(prefix);
    out.append(detail_utf8.data(), detail_utf8.size());
    return out;
}

PipelineTraceAnalysis AnalyzeLogIntoPipelineTrace(std::string_view log_utf8) {
    PipelineTraceAnalysis tr;
    ResetPipelineStages(tr);

    size_t pos = 0;
    while (pos < log_utf8.size()) {
        size_t nl = log_utf8.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
                                    ? log_utf8.substr(pos)
                                    : log_utf8.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        // Start of a fresh wired capture attempt resets per-attempt stage state so earlier retries don't mix
        if (line.find("[啟動] 有線擷取") != std::string_view::npos ||
            line.find("[啟動] iOS 有線擷取") != std::string_view::npos ||
            line.find("[啟動] Android 有線擷取") != std::string_view::npos ||
            line.find("[Start] Wired capture") != std::string_view::npos ||
            line.find("[Start] iOS wired capture") != std::string_view::npos ||
            line.find("[Start] Android wired capture") != std::string_view::npos) {
            ResetPipelineStages(tr);
            tr.has_session = true;
            tr.attempt_count = 0;
            tr.prior_failed_stage = 0;
            tr.prior_furthest_stage = 0;
            tr.prior_fail_detail_utf8.clear();
        } else if ((line.find("[Host] Waiting for iPhone") != std::string_view::npos ||
                    line.find("[Host] Waiting for Android") != std::string_view::npos) &&
                   !tr.has_session) {
            tr.has_session = true;
        }

        constexpr std::string_view kStagePrefix = "[Stage S";
        size_t sp = line.find(kStagePrefix);
        if (sp != std::string_view::npos && sp + 11 <= line.size()) {
            char d0 = line[sp + 8];
            char d1 = line[sp + 9];
            if (d0 >= '0' && d0 <= '9' && d1 >= '0' && d1 <= '9' && line[sp + 10] == '|') {
                int snum = (d0 - '0') * 10 + (d1 - '0');
                size_t close_br = line.find(']', sp + 11);
                if (snum >= 1 && snum <= static_cast<int>(kPipelineStageCount) &&
                    close_br != std::string_view::npos) {
                    std::string_view st_tok = line.substr(sp + 11, close_br - (sp + 11));
                    StageTraceState st = ParseStageStateToken(st_tok);
                    if (st != StageTraceState::NotReached) {
                        size_t d_start = close_br + 1;
                        while (d_start < line.size() && line[d_start] == ' ') {
                            ++d_start;
                        }
                        tr.has_session = true;
                        if (snum == 1) {
                            // A new S01 after later stages were recorded = host retried OpenAndClaim (new attempt)
                            int furthest = 0;
                            int failed = 0;
                            for (size_t k = 0; k < kPipelineStageCount; ++k) {
                                if (tr.stages[k].state != StageTraceState::NotReached) {
                                    furthest = static_cast<int>(k + 1U);
                                }
                                if (tr.stages[k].state == StageTraceState::Failed && failed == 0) {
                                    failed = static_cast<int>(k + 1U);
                                }
                            }
                            if (furthest >= 2 || failed != 0) {
                                tr.prior_furthest_stage = furthest;
                                tr.prior_failed_stage = failed;
                                tr.prior_fail_detail_utf8 =
                                    (failed != 0) ? tr.stages[failed - 1].detail_utf8 : std::string();
                                ResetPipelineStages(tr);
                                ++tr.attempt_count;
                            } else if (tr.attempt_count == 0) {
                                tr.attempt_count = 1;
                            }
                        }
                        auto& slot = tr.stages[snum - 1];
                        slot.state = st;
                        slot.detail_utf8.assign(line.substr(d_start));
                    }
                }
            }
        }

        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }

    for (size_t i = 0; i < kPipelineStageCount; ++i) {
        StageTraceState st = tr.stages[i].state;
        int num = static_cast<int>(i + 1U);
        if (st == StageTraceState::Passed || st == StageTraceState::Skipped) {
            tr.last_passed_stage = num;
        } else if (st == StageTraceState::Failed && tr.failed_stage == 0) {
            tr.failed_stage = num;
        } else if (st == StageTraceState::Waiting) {
            tr.waiting_stage = num;
        }
    }
    return tr;
}

std::string FormatPipelineTraceReport(const PipelineTraceAnalysis& trace, AppLanguage lang) {
    const bool en = (lang == AppLanguage::EnUS);
    std::string out;
    out.reserve(2048);

    if (!trace.has_session) {
        out += en ? "- No wired capture attempt recorded in this session yet (click 'Start Capture' first to record full S01..S12 trace).\n"
                  : "- 本次執行尚未發起有線擷取（請先點擊一次「開始擷取」，系統即會完整記錄 S01..S12 每一步驟狀態與回傳碼）。\n";
        return out;
    }

    if (trace.failed_stage >= 1 && trace.failed_stage <= static_cast<int>(kPipelineStageCount)) {
        const auto& slot = trace.stages[trace.failed_stage - 1];
        const auto& lbl = kStageLabels[trace.failed_stage - 1];
        out += en ? ">>> EXACT FAILURE STAGE: " : ">>> 明確故障環節定位：";
        out += (en ? lbl.en : lbl.zh);
        if (!slot.detail_utf8.empty()) {
            out += " — " + slot.detail_utf8;
        }
        out += "\n";
    } else if (trace.waiting_stage >= 1 && trace.waiting_stage <= static_cast<int>(kPipelineStageCount) &&
               trace.stages[kPipelineStageCount - 1].state != StageTraceState::Passed) {
        const auto& slot = trace.stages[trace.waiting_stage - 1];
        const auto& lbl = kStageLabels[trace.waiting_stage - 1];
        out += en ? ">>> CURRENT STALLED / WAITING STAGE: " : ">>> 目前停留／等待環節：";
        out += (en ? lbl.en : lbl.zh);
        if (!slot.detail_utf8.empty()) {
            out += " — " + slot.detail_utf8;
        }
        out += "\n";
    } else if (trace.stages[kPipelineStageCount - 1].state == StageTraceState::Passed) {
        out += en ? ">>> ALL 12 STAGES PASSED: Live video frames decoded & published successfully.\n"
                  : ">>> 全部 12 階段皆已通過：視訊影格已成功解碼並輸出至共享記憶體。\n";
    }

    if (trace.attempt_count > 1) {
        out += en ? "- Connection attempts in this capture session: " : "- 本次擷取期間主機已重試連線次數：";
        out += std::to_string(trace.attempt_count);
        out += en ? " (checklist below shows the LATEST attempt)\n" : " 次（下方清單顯示「最新一次」嘗試）\n";
        if (trace.prior_furthest_stage > 0) {
            out += en ? "- Previous attempt reached up to: " : "- 上一次嘗試最遠到達：";
            out += (en ? kStageLabels[trace.prior_furthest_stage - 1].en : kStageLabels[trace.prior_furthest_stage - 1].zh);
            out += "\n";
        }
        if (trace.prior_failed_stage > 0) {
            out += en ? "- Previous attempt failed at: " : "- 上一次嘗試故障於：";
            out += (en ? kStageLabels[trace.prior_failed_stage - 1].en : kStageLabels[trace.prior_failed_stage - 1].zh);
            if (!trace.prior_fail_detail_utf8.empty()) {
                out += " — " + trace.prior_fail_detail_utf8;
            }
            out += "\n";
        }
    }

    for (size_t i = 0; i < kPipelineStageCount; ++i) {
        const auto& slot = trace.stages[i];
        const auto& lbl = kStageLabels[i];
        out += "  [";
        out += StageStateTag(slot.state);
        out += "] ";
        out += (en ? lbl.en : lbl.zh);
        out += " : ";
        if (!slot.detail_utf8.empty()) {
            out += slot.detail_utf8;
        } else if (slot.state == StageTraceState::NotReached) {
            out += en ? "(Not reached)" : "（尚未進入此階段）";
        }
        out += "\n";
    }
    return out;
}

std::string DescribeProcessExitCode(uint32_t exit_code, AppLanguage lang) {
    char hex_buf[32] = {0};
    std::snprintf(hex_buf, sizeof(hex_buf), "0x%08X (%u)", exit_code, exit_code);
    std::string s = hex_buf;
    const bool en = (lang == AppLanguage::EnUS);

    switch (exit_code) {
        case 0U:
            return s + (en ? " — Normal exit" : " — 正常結束");
        case 1U:
            return s + (en ? " — Initialization error (see TJCAP-E code above, e.g. missing files, USB driver, ADB, or shared memory failure)"
                           : " — 初始化錯誤（請查看上方對應 TJCAP-E 錯誤碼，如缺少檔案、USB 驅動、ADB 或共享記憶體失敗）");
        case 0xC0000135U:
            return s + (en ? " — STATUS_DLL_NOT_FOUND (missing required system DLL or incomplete ZIP extraction)"
                           : " — STATUS_DLL_NOT_FOUND（系統缺少必要系統 DLL 或未完整解壓縮程式資料夾）");
        case 0xC000007BU:
            return s + (en ? " — STATUS_INVALID_IMAGE_FORMAT (32/64-bit DLL mismatch or corrupted file)"
                           : " — STATUS_INVALID_IMAGE_FORMAT（32/64 位元 DLL 混用或檔案損毀）");
        case 0xC0000005U:
            return s + (en ? " — STATUS_ACCESS_VIOLATION (memory access violation, possibly GPU driver or external module fault)"
                           : " — STATUS_ACCESS_VIOLATION（記憶體存取違規，可能為顯示卡驅動或外部元件異常）");
        case 0xC0000409U:
            return s + (en ? " — STATUS_STACK_BUFFER_OVERRUN / FAST_FAIL (security mitigation triggered)"
                           : " — STATUS_STACK_BUFFER_OVERRUN / FAST_FAIL（安全防護攔截異常狀態）");
        default:
            return s + (en ? " — Unexpected exit code" : " — 非預期結束代碼");
    }
}

std::string RedactSensitiveReportText(std::string_view raw_utf8) {
    std::string s(raw_utf8);

    // 1. Mask Windows/macOS/Linux user profile directory names: Users\<name>\ or /home/<name>/
    std::string low = ToLowerCopy(s);
    size_t search_pos = 0;
    while (search_pos < s.size()) {
        low = ToLowerCopy(s);
        size_t u_pos = low.find("users", search_pos);
        if (u_pos == std::string::npos) {
            break;
        }
        size_t sep1 = u_pos + 5;
        if (sep1 < s.size() && (s[sep1] == '\\' || s[sep1] == '/')) {
            size_t name_start = sep1 + 1;
            size_t name_end = name_start;
            while (name_end < s.size() && s[name_end] != '\\' && s[name_end] != '/' &&
                   s[name_end] != '\r' && s[name_end] != '\n' && s[name_end] != '"') {
                ++name_end;
            }
            if (name_end > name_start && name_end < s.size() && (s[name_end] == '\\' || s[name_end] == '/')) {
                std::string token = s.substr(name_start, name_end - name_start);
                if (token != "<USER>" && token != "Public" && token != "Default") {
                    s.replace(name_start, name_end - name_start, "<USER>");
                    search_pos = name_start + 6;
                    continue;
                }
            }
        }
        search_pos = u_pos + 5;
    }

    search_pos = 0;
    while (search_pos < s.size()) {
        size_t h_pos = s.find("/home/", search_pos);
        if (h_pos == std::string::npos) break;
        size_t name_start = h_pos + 6;
        size_t name_end = name_start;
        while (name_end < s.size() && s[name_end] != '/' && s[name_end] != '\r' && s[name_end] != '\n') {
            ++name_end;
        }
        if (name_end > name_start && name_end < s.size() && s[name_end] == '/') {
            std::string token = s.substr(name_start, name_end - name_start);
            if (token != "<USER>") {
                s.replace(name_start, name_end - name_start, "<USER>");
                search_pos = name_start + 6;
                continue;
            }
        }
        search_pos = h_pos + 6;
    }

    // 2. Mask explicit "Serial=<value>", "serial=<value>", and ADB "-s <serial>" fields
    const char* kMarkers[] = {"Serial=", "serial=", "-s "};
    for (const char* marker : kMarkers) {
        size_t mlen = std::strlen(marker);
        search_pos = 0;
        while (search_pos < s.size()) {
            size_t spos = s.find(marker, search_pos);
            if (spos == std::string::npos) {
                break;
            }
            size_t val_start = spos + mlen;
            while (val_start < s.size() && s[val_start] == ' ') ++val_start;
            size_t val_end = val_start;
            while (val_end < s.size() &&
                   (std::isalnum(static_cast<unsigned char>(s[val_end])) ||
                    s[val_end] == '-' || s[val_end] == '_' || s[val_end] == ':' || s[val_end] == '.')) {
                ++val_end;
            }
            size_t len = val_end - val_start;
            std::string val = s.substr(val_start, len);
            if (len > 4 && val != "N/A" && val.find("REDACTED") == std::string::npos) {
                std::string masked = val.substr(0, 4) + "****-REDACTED";
                s.replace(val_start, len, masked);
                search_pos = val_start + masked.size();
            } else {
                search_pos = val_end;
            }
        }
    }

    // 3. Mask standalone 25-char dashed UDIDs, 36-char HostID/SystemBUID UUIDs, and classic 40-char hex UDIDs
    for (size_t i = 0; i + 25 <= s.size(); ++i) {
        // Pattern C: 36-char UUID (8-4-4-4-12, e.g. HostID / SystemBUID) — preserve known DirectShow CLSID
        if (i + 36 <= s.size() &&
            s[i + 8] == '-' && s[i + 13] == '-' && s[i + 18] == '-' && s[i + 23] == '-') {
            bool prev_hex = (i > 0 && IsHexChar(s[i - 1]));
            bool next_hex = (i + 36 < s.size() && IsHexChar(s[i + 36]));
            if (!prev_hex && !next_hex) {
                bool ok36 = true;
                for (size_t k = 0; k < 36; ++k) {
                    if (k == 8 || k == 13 || k == 18 || k == 23) continue;
                    if (!IsHexChar(s[i + k])) {
                        ok36 = false;
                        break;
                    }
                }
                if (ok36 && ToLowerCopy(s.substr(i, 8)) != "8e74a2b1" && ToLowerCopy(s.substr(i, 8)) != "8e74a2b2") {
                    std::string masked = s.substr(i, 4) + "****-UUID-REDACTED";
                    s.replace(i, 36, masked);
                    i += masked.size() - 1;
                    continue;
                }
            }
        }
        // Pattern A: 8 hex + '-' + 16 hex (25 chars, iPhone XS / iPad Pro 2018+)
        if (s[i + 8] == '-') {
            bool ok = true;
            for (size_t k = 0; k < 25; ++k) {
                if (k == 8) continue;
                if (!IsHexChar(s[i + k])) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                std::string masked = s.substr(i, 4) + "****-REDACTED";
                s.replace(i, 25, masked);
                i += masked.size() - 1;
                continue;
            }
        }
        // Pattern B: 40 contiguous hex chars (classic Apple UDID)
        if (i + 40 <= s.size()) {
            bool prev_hex = (i > 0 && IsHexChar(s[i - 1]));
            bool next_hex = (i + 40 < s.size() && IsHexChar(s[i + 40]));
            if (!prev_hex && !next_hex) {
                bool ok40 = true;
                for (size_t k = 0; k < 40; ++k) {
                    if (!IsHexChar(s[i + k])) {
                        ok40 = false;
                        break;
                    }
                }
                if (ok40) {
                    std::string masked = s.substr(i, 4) + "****-REDACTED";
                    s.replace(i, 40, masked);
                    i += masked.size() - 1;
                }
            }
        }
    }

    return s;
}

std::string BuildGitHubNewIssueUrl(
    std::string_view owner,
    std::string_view repo,
    std::string_view app_version,
    DiagCode primary_code,
    std::string_view short_summary_utf8,
    AppLanguage lang) {
    const bool en = (lang == AppLanguage::EnUS);
    const auto& spec = LookupDiagSpec(primary_code, lang);
    std::string title = (en ? "[Bug Report] TJCap v" : "[診斷回報] TJCap v") + std::string(app_version);
    if (primary_code != DiagCode::None) {
        title += " — ";
        title += spec.code_str;
        title += " ";
        title += spec.title_utf8;
    }

    std::string body;
    if (en) {
        body =
            "### Summary\n"
            "(Device model, iOS / Android version, USB cable/port)\n\n"
            "### Detected Status\n";
        body += "- Version: `v" + std::string(app_version) + "`\n";
        if (primary_code != DiagCode::None) {
            body += std::string("- Code: `") + spec.code_str + "` (" + spec.title_utf8 + ")\n";
        }
        if (!short_summary_utf8.empty()) {
            body += "- Detail: " + RedactSensitiveReportText(short_summary_utf8) + "\n";
        }
        body +=
            "\n### Diagnostic Report (Redacted)\n"
            "Report copied to clipboard — press `Ctrl + V` below:\n\n"
            "```text\n"
            "(Paste diagnostic report here)\n"
            "```\n";
    } else {
        body =
            "### 問題描述\n"
            "（請補充裝置型號、iOS / Android 版本與使用線材）\n\n"
            "### 偵測摘要\n";
        body += "- 版本：`v" + std::string(app_version) + "`\n";
        if (primary_code != DiagCode::None) {
            body += std::string("- 錯誤碼：`") + spec.code_str + "` (" + spec.title_utf8 + ")\n";
        }
        if (!short_summary_utf8.empty()) {
            body += "- 摘要：" + RedactSensitiveReportText(short_summary_utf8) + "\n";
        }
        body +=
            "\n### 診斷報告（已脫敏）\n"
            "報告已複製至剪貼簿，請於下方區塊按 `Ctrl + V` 貼上：\n\n"
            "```text\n"
            "（按 Ctrl+V 貼上診斷報告）\n"
            "```\n";
    }

    std::string url = "https://github.com/";
    url.append(owner.data(), owner.size());
    url.push_back('/');
    url.append(repo.data(), repo.size());
    url += "/issues/new?title=" + UrlEncodeRfc3986(title) + "&body=" + UrlEncodeRfc3986(body);
    return url;
}

#endif  // TJCAP_USE_RUST_CORE

}  // namespace ios_vcam

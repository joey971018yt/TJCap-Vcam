# Third-Party Open Source Notices

TJCap 隨附以下獨立編譯之第三方開源元件，皆透過獨立行程、執行期動態載入或作業系統驅動層呼叫，未與主程式靜態連結。

## 1. Android SDK Platform-Tools — ADB (`runtime/adb.exe`, `runtime/AdbWinApi.dll`, `runtime/AdbWinUsbApi.dll`)
- 原始碼：https://android.googlesource.com/platform/packages/modules/adb
- 授權條款：Apache License, Version 2.0 (Apache-2.0)
- 使用方式：作為獨立執行檔於 Android 模式建立本機 USB 偵錯轉發通道。

## 2. scrcpy-server (`runtime/tjcap-server.jar`, upstream `scrcpy-server v5.0.1`)
- 原始碼：https://github.com/Genymobile/scrcpy
- 版權聲明：Copyright (C) 2018 Genymobile / Romain Vimont
- 授權條款：Apache License, Version 2.0 (Apache-2.0)
- 使用方式：於 Android ADB 直連模式透過 `app_process` 在手機端執行硬體 H.264 螢幕編碼與音訊串流。

## 3. libusb (`libusb-1.0.dll`)
- 原始碼：https://github.com/libusb/libusb
- 授權條款：GNU Lesser General Public License v2.1 (LGPL-2.1)
- 使用方式：執行期透過 `LoadLibraryExW` 動態載入，使用者可自行替換相容版本之 `libusb-1.0.dll`。

## 4. libusb-win32 (`drivers/libusb0.sys`, `drivers/libusb0.dll`)
- 原始碼：https://github.com/mcuee/libusb-win32
- 數位簽章：GlobalSign GCC R45 EV CodeSigning CA / Microsoft WHQL 相容簽章
- 授權條款：
  - `libusb0.sys`（核心態過濾驅動）：GNU General Public License v3.0 (GPL-3.0)，見 `drivers/COPYING_GPL.txt`
  - `libusb0.dll`（使用者態程式庫）：GNU Lesser General Public License v2.1 (LGPL-2.1)，見 `drivers/COPYING_LGPL.txt`

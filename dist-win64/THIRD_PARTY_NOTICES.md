# Third-Party Open Source Notices

TJCap for iOS 隨附以下獨立編譯之第三方開源元件，皆透過執行期動態載入或作業系統驅動層呼叫，未與主程式靜態連結。

## 1. libusb (`libusb-1.0.dll`)
- 原始碼：https://github.com/libusb/libusb
- 授權條款：GNU Lesser General Public License v2.1 (LGPL-2.1)
- 使用方式：執行期透過 `LoadLibraryExW` 動態載入，使用者可自行替換相容版本之 `libusb-1.0.dll`。

## 2. libusb-win32 (`drivers/libusb0.sys`, `drivers/libusb0.dll`)
- 原始碼：https://github.com/mcuee/libusb-win32
- 數位簽章：GlobalSign GCC R45 EV CodeSigning CA / Microsoft WHQL 相容簽章
- 授權條款：
  - `libusb0.sys`（核心態過濾驅動）：GNU General Public License v3.0 (GPL-3.0)，見 `drivers/COPYING_GPL.txt`
  - `libusb0.dll`（使用者態程式庫）：GNU Lesser General Public License v2.1 (LGPL-2.1)，見 `drivers/COPYING_LGPL.txt`

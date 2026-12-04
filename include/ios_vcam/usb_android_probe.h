#pragma once

#include "ios_vcam/usb_link_speed.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ios_vcam {

enum class AdbDeviceState {
    None,
    Authorized,    // "device" -> ready to stream!
    Unauthorized,  // "unauthorized" -> user needs to tap "Allow USB debugging" on phone screen
    Offline,       // "offline" -> cable glitch or ADB handshake pending
    NoPermissions, // driver / WinUSB access issue
};

struct AdbDeviceEntry {
    std::string serial;
    AdbDeviceState state = AdbDeviceState::None;
    std::string model;
    std::string product;
    std::string device_codename;
    bool is_wireless = false;  // true if serial looks like ip:port or _adb-tls-connect
};

// Pure C++20 parser for `adb devices -l` output (unit-tested on Linux & Windows)
std::vector<AdbDeviceEntry> ParseAdbDevicesOutput(std::string_view raw_output);

// Resolves bundled runtime/adb.exe and runtime/tjcap-server.jar relative to base_dir
std::filesystem::path ResolveBundledAdbPath(const std::filesystem::path& base_dir);
std::filesystem::path ResolveBundledServerJarPath(const std::filesystem::path& base_dir);

struct AndroidUsbProbeSummary {
    bool usb_android_present = false;
    bool usb_adb_interface_present = false;  // Class 0xFF SubClass 0x42 Protocol 0x01 exposed
    UsbLinkSpeed usb_speed = UsbLinkSpeed::Unknown;
    uint16_t bcd_usb = 0;
    std::string usb_hardware_desc;

    std::vector<AdbDeviceEntry> adb_devices;
};

// Pure C++20 classifier used to ensure optional AOA filter attachment NEVER touches non-phone USB nodes
// (such as MediaTek/Qualcomm onboard Wi-Fi/Bluetooth, USB Hubs, HID mice/keyboards, mass storage SSDs, or webcams)
bool IsStrictAoaCandidateUsbNode(
    const std::vector<std::wstring>& hardware_ids,
    const std::vector<std::wstring>& compatible_ids,
    std::wstring_view service_name = L"",
    std::wstring_view class_name = L"");

// Non-intrusively probes Windows SetupAPI + USB Hub IOCTLs for connected Android USB hardware & link speed
// If out_usb_problem_code != nullptr, reports non-zero Windows CM_PROB_* fault code if a matching USB node has failed
UsbLinkSpeed ProbeConnectedAndroidLinkSpeed(
    uint16_t* out_bcd_usb = nullptr,
    bool* out_any_android_usb = nullptr,
    bool* out_adb_iface_found = nullptr,
    std::string* out_hw_desc = nullptr,
    uint32_t* out_usb_problem_code = nullptr);

// Runs a fast hidden `adb devices -l` query using bundled runtime/adb.exe (only starts daemon if requested or USB present)
bool QueryConnectedAdbDevices(
    const std::filesystem::path& adb_exe_path,
    std::vector<AdbDeviceEntry>& out_devices,
    std::string* out_error = nullptr,
    uint32_t timeout_ms = 2500U);

}  // namespace ios_vcam

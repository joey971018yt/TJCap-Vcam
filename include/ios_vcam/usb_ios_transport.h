#pragma once

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

namespace ios_vcam {

// Matches libusb_speed enum values for USB link speed detection
enum class UsbLinkSpeed : int {
    Unknown = 0,
    Low_1_5Mbps = 1,       // USB 1.0 Low-Speed (1.5 Mbps)
    Full_12Mbps = 2,       // USB 1.1 Full-Speed (12 Mbps)
    High_480Mbps = 3,      // USB 2.0 High-Speed (480 Mbps)
    Super_5Gbps = 4,       // USB 3.0 / 3.2 Gen 1 SuperSpeed (5 Gbps)
    SuperPlus_10Gbps = 5,  // USB 3.1 / 3.2 Gen 2 SuperSpeed+ (10 Gbps)
    SuperPlus_20Gbps = 6,  // USB 3.2 Gen 2x2 SuperSpeed+ (20 Gbps)
};

// Strictly validates normal-mode Apple iPhone / iPad / iPod Touch USB Product IDs (0x1290..0x12AF).
// Excludes DFU (0x1227), Recovery/iBoot (0x1281), and legacy classic iPods so filters never touch boot/restore modes.
inline constexpr bool IsAppleIosProductId(uint16_t pid) {
    return (pid >= 0x1290U && pid <= 0x12AFU);
}

// Strictly validates a Windows USB Hardware ID string for an Apple iOS composite parent node:
// must contain VID_05AC & PID_1290..12AF and must NOT be a child interface (&MI_xx).
inline bool IsAppleIosParentHardwareId(std::string_view hwid) {
    std::string low;
    low.reserve(hwid.size());
    for (char c : hwid) {
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    if (low.find("&mi_") != std::string::npos) {
        return false;
    }
    size_t pos = low.find("vid_05ac&pid_");
    if (pos == std::string::npos) {
        return false;
    }
    size_t hex_start = pos + 13;  // strlen("vid_05ac&pid_")
    if (hex_start + 4 > low.size()) {
        return false;
    }
    uint16_t pid = 0;
    for (size_t i = 0; i < 4; ++i) {
        char ch = low[hex_start + i];
        uint16_t nib = 0;
        if (ch >= '0' && ch <= '9') {
            nib = static_cast<uint16_t>(ch - '0');
        } else if (ch >= 'a' && ch <= 'f') {
            nib = static_cast<uint16_t>(10 + (ch - 'a'));
        } else {
            return false;
        }
        pid = static_cast<uint16_t>((pid << 4) | nib);
    }
    return IsAppleIosProductId(pid);
}

// Returns true if the active Windows function driver service on an Apple parent device is a Zadig-style
// full replacement (WinUSB / libusbK / libusb0) onto which attaching libusb0 UpperFilter would stack-conflict.
inline bool IsConflictingUsbFunctionDriver(std::string_view service_name) {
    std::string low;
    low.reserve(service_name.size());
    for (char c : service_name) {
        low.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return (low == "winusb" || low == "libusbk" || low == "libusb0");
}

// Returns human-readable USB link speed description
inline const char* UsbLinkSpeedName(UsbLinkSpeed speed) {
    switch (speed) {
        case UsbLinkSpeed::Low_1_5Mbps:
            return "USB 1.0 Low-Speed (1.5 Mbps)";
        case UsbLinkSpeed::Full_12Mbps:
            return "USB 1.1 Full-Speed (12 Mbps)";
        case UsbLinkSpeed::High_480Mbps:
            return "USB 2.0 High-Speed (480 Mbps)";
        case UsbLinkSpeed::Super_5Gbps:
            return "USB 3.0 SuperSpeed (5 Gbps)";
        case UsbLinkSpeed::SuperPlus_10Gbps:
            return "USB 3.2 Gen 2 SuperSpeed+ (10 Gbps)";
        case UsbLinkSpeed::SuperPlus_20Gbps:
            return "USB 3.2 Gen 2x2 SuperSpeed+ (20 Gbps)";
        default:
            return "Unknown Speed";
    }
}

// Returns the maximum selectable resolution long-edge cap allowed for a given USB link speed tier
inline constexpr uint32_t MaxSelectableDimForUsbSpeed(UsbLinkSpeed speed) {
    switch (speed) {
        case UsbLinkSpeed::Super_5Gbps:
        case UsbLinkSpeed::SuperPlus_10Gbps:
        case UsbLinkSpeed::SuperPlus_20Gbps:
            return 3840U;  // USB 3.x (5-20 Gbps): unlock full 2.8K / 4K unrestricted native tier
        case UsbLinkSpeed::High_480Mbps:
            return 2560U;  // USB 2.0 (480 Mbps): cap selectable max at 2K (2560p)
        case UsbLinkSpeed::Low_1_5Mbps:
        case UsbLinkSpeed::Full_12Mbps:
            return 1280U;  // USB 1.1 (12 Mbps): cap selectable max at 720p (1280p)
        default:
            return 2560U;  // Unplugged / unknown: conservative 2K cap until USB 3.x is detected
    }
}

struct QtUsbConfigMatch {
    bool found_qt = false;
    int qt_config_value = -1;
    int qt_interface_number = -1;
    int qt_alt_setting = 0;
    uint8_t bulk_in_ep = 0;
    uint8_t bulk_out_ep = 0;

    // USBMux interface coexisting inside the QuickTime Valeria configuration (e.g. Config 5)
    bool found_qt_usbmux = false;
    int qt_usbmux_interface_number = -1;
    uint8_t qt_usbmux_in_ep = 0;
    uint8_t qt_usbmux_out_ep = 0;
    uint16_t qt_usbmux_out_max_pkt = 512;

    // Standard initial USBMux-only configuration (e.g. Config 4)
    bool found_usbmux = false;
    int usbmux_config_value = 1;
    int usbmux_interface_number = -1;
    uint8_t usbmux_in_ep = 0;
    uint8_t usbmux_out_ep = 0;
    uint16_t usbmux_out_max_pkt = 512;

    uint8_t live_num_configs = 0;
    std::string layout_summary;
};

// Parses a raw USB_CONFIGURATION_DESCRIPTOR byte block (fetched directly via GET_DESCRIPTOR 0x80/0x06)
// so re-enumerated Valeria Config #5 is detected immediately even when libusb0.dll's usb_find_devices()
// retains a stale 4-configuration cache for the reused \\.\libusb0-XXXX filter slot filename.
inline bool AccumulateRawUsbConfigDescriptor(std::span<const uint8_t> raw_cfg, QtUsbConfigMatch& m) {
    if (raw_cfg.size() < 9 || raw_cfg[0] < 9 || raw_cfg[1] != 0x02U) {
        return false;
    }
    const uint16_t total_len =
        static_cast<uint16_t>(raw_cfg[2] | (static_cast<uint16_t>(raw_cfg[3]) << 8));
    const size_t limit =
        (total_len >= 9U && total_len <= raw_cfg.size()) ? static_cast<size_t>(total_len) : raw_cfg.size();
    const int num_intf_hdr = static_cast<int>(raw_cfg[4]);
    const int cfg_val = static_cast<int>(raw_cfg[5]);

    bool has_qt_in_cfg = false;
    bool has_mux_in_cfg = false;
    int mux_intf = -1;
    uint8_t mux_in = 0, mux_out = 0;
    uint16_t mux_out_mps = 512;

    bool in_alt = false;
    int cur_intf = -1, cur_alt = 0;
    uint8_t cur_cls = 0, cur_sub = 0, cur_proto = 0;
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t ep_out_mps = 512;
    std::string cfg_if_desc;

    auto flush_alt = [&]() {
        if (!in_alt) {
            return;
        }
        char ibuf[48] = {0};
        if (ep_in != 0 || ep_out != 0) {
            std::snprintf(
                ibuf,
                sizeof(ibuf),
                "%sIf%d.%d=%02X/%02X/%02X[%02X,%02X]",
                cfg_if_desc.empty() ? "" : ",",
                cur_intf,
                cur_alt,
                cur_cls,
                cur_sub,
                cur_proto,
                ep_in,
                ep_out);
        } else {
            std::snprintf(
                ibuf,
                sizeof(ibuf),
                "%sIf%d.%d=%02X/%02X/%02X",
                cfg_if_desc.empty() ? "" : ",",
                cur_intf,
                cur_alt,
                cur_cls,
                cur_sub,
                cur_proto);
        }
        cfg_if_desc += ibuf;

        if (cur_cls == 0xFFU && cur_sub == 0xFEU && (cur_proto == 0x02U || mux_intf < 0)) {
            has_mux_in_cfg = true;
            if (ep_in != 0 && ep_out != 0) {
                mux_intf = cur_intf;
                mux_in = ep_in;
                mux_out = ep_out;
                mux_out_mps = ep_out_mps;
            }
        }
        if (cur_cls == 0xFFU && cur_sub == 0x2AU) {
            if (ep_in != 0 && ep_out != 0 && !has_qt_in_cfg) {
                m.found_qt = true;
                m.qt_config_value = cfg_val;
                m.qt_interface_number = cur_intf;
                m.qt_alt_setting = cur_alt;
                m.bulk_in_ep = ep_in;
                m.bulk_out_ep = ep_out;
                has_qt_in_cfg = true;
            }
        }
        in_alt = false;
    };

    size_t off = raw_cfg[0];
    while (off + 2 <= limit) {
        const uint8_t d_len = raw_cfg[off];
        const uint8_t d_type = raw_cfg[off + 1];
        if (d_len < 2U || off + d_len > limit) {
            break;
        }
        if (d_type == 0x04U && d_len >= 9U) {
            flush_alt();
            in_alt = true;
            cur_intf = static_cast<int>(raw_cfg[off + 2]);
            cur_alt = static_cast<int>(raw_cfg[off + 3]);
            cur_cls = raw_cfg[off + 5];
            cur_sub = raw_cfg[off + 6];
            cur_proto = raw_cfg[off + 7];
            ep_in = 0;
            ep_out = 0;
            ep_out_mps = 512;
        } else if (d_type == 0x05U && d_len >= 7U && in_alt) {
            const uint8_t addr = raw_cfg[off + 2];
            const uint8_t attr = raw_cfg[off + 3];
            uint16_t mps = static_cast<uint16_t>(
                (raw_cfg[off + 4] | (static_cast<uint16_t>(raw_cfg[off + 5]) << 8)) & 0x07FFU);
            if (mps != 64U && mps != 512U && mps != 1024U) {
                mps = 512U;
            }
            if ((attr & 0x03U) == 0x02U) {
                if ((addr & 0x80U) != 0) {
                    if (ep_in == 0) ep_in = addr;
                } else {
                    if (ep_out == 0) {
                        ep_out = addr;
                        ep_out_mps = mps;
                    }
                }
            }
        }
        off += d_len;
    }
    flush_alt();

    char cprefix[32] = {0};
    std::snprintf(cprefix, sizeof(cprefix), "%sCfg#%d(%dif:", m.layout_summary.empty() ? "" : " ", cfg_val, num_intf_hdr);
    m.layout_summary += cprefix;
    m.layout_summary += cfg_if_desc;
    m.layout_summary += ")";

    if (has_qt_in_cfg && mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
        m.found_qt_usbmux = true;
        m.qt_usbmux_interface_number = mux_intf;
        m.qt_usbmux_in_ep = mux_in;
        m.qt_usbmux_out_ep = mux_out;
        m.qt_usbmux_out_max_pkt = mux_out_mps;
    }
    if (has_mux_in_cfg && !has_qt_in_cfg) {
        m.usbmux_config_value = cfg_val;
        if (mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
            m.found_usbmux = true;
            m.usbmux_interface_number = mux_intf;
            m.usbmux_in_ep = mux_in;
            m.usbmux_out_ep = mux_out;
            m.usbmux_out_max_pkt = mux_out_mps;
        }
    }
    return true;
}

struct UsbTransportConfig {
    std::string preferred_udid;
    uint32_t read_timeout_ms = 100;
    uint32_t write_timeout_ms = 500;
    std::function<void(std::string_view)> on_status_log;
};

class UsbIosTransport {
public:
    using OnUsbDataFn = std::function<bool(std::span<const uint8_t>)>;

    UsbIosTransport();
    ~UsbIosTransport();

    UsbIosTransport(const UsbIosTransport&) = delete;
    UsbIosTransport& operator=(const UsbIosTransport&) = delete;

    // Non-intrusive static probe: queries USB Hub link speed of any attached iPhone/iPad
    // via libusb_get_device_speed without opening or switching the device configuration!
    static UsbLinkSpeed ProbeConnectedIosLinkSpeed(uint16_t* out_bcd_usb = nullptr);

    // Dynamically loads libusb-1.0.dll
    bool Initialize(std::string* out_error = nullptr);

    // Discovers iPhone/iPad (VID 0x05AC), enables hidden QuickTime config (0x40, 0x52, 0x00, 0x02)
    // if SubClass 0x2A is not yet exposed, and claims the Bulk AV endpoints.
    // Honors optional stop_flag so GUI stop requests abort promptly without leaving USB handles wedged.
    bool OpenAndClaimQuickTimeInterface(
        const UsbTransportConfig& cfg,
        std::string* out_error = nullptr,
        const std::atomic<bool>* stop_flag = nullptr);

    // Thread-safe Bulk OUT write
    bool SendBulk(std::span<const uint8_t> data);

    // Blocking Bulk IN loop until stop_flag becomes true or device disconnects
    bool RunBulkReadLoop(const std::atomic<bool>& stop_flag, const OnUsbDataFn& on_data, std::string* out_error = nullptr);

    // Restores standard USBMux configuration (when device_alive is true) and closes libusb handles cleanly
    void CloseAndRestoreUsbMux(bool device_alive = true);

    bool IsDeviceDisconnected() const;
    std::string ConnectedDeviceDescription() const { return device_desc_; }
    UsbLinkSpeed ConnectedLinkSpeed() const { return connected_speed_; }
    std::string GetTransportDiagSummary() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::mutex write_mutex_;
    std::string device_desc_;
    UsbLinkSpeed connected_speed_ = UsbLinkSpeed::Unknown;
};

}  // namespace ios_vcam

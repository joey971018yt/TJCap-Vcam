#include "ios_vcam/ios_standalone_pair.h"
#include "ios_vcam/usb_ios_transport.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ios_vcam {

#ifdef _WIN32
namespace {

#define LIBUSB_CALL WINAPI

struct libusb_context;
struct libusb_device;
struct libusb_device_handle;

#pragma pack(push, 1)
struct libusb_device_descriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass;
    uint8_t bDeviceSubClass;
    uint8_t bDeviceProtocol;
    uint8_t bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t iManufacturer;
    uint8_t iProduct;
    uint8_t iSerialNumber;
    uint8_t bNumConfigurations;
};
#pragma pack(pop)

struct libusb_endpoint_descriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
    uint8_t bRefresh;
    uint8_t bSynchAddress;
    const unsigned char* extra;
    int extra_length;
};

struct libusb_interface_descriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bInterfaceNumber;
    uint8_t bAlternateSetting;
    uint8_t bNumEndpoints;
    uint8_t bInterfaceClass;
    uint8_t bInterfaceSubClass;
    uint8_t bInterfaceProtocol;
    uint8_t iInterface;
    const libusb_endpoint_descriptor* endpoint;
    const unsigned char* extra;
    int extra_length;
};

struct libusb_interface {
    const libusb_interface_descriptor* altsetting;
    int num_altsetting;
};

struct libusb_config_descriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces;
    uint8_t bConfigurationValue;
    uint8_t iConfiguration;
    uint8_t bmAttributes;
    uint8_t MaxPower;
    const libusb_interface* interface;
    const unsigned char* extra;
    int extra_length;
};

struct LibUsbApi {
    HMODULE dll = nullptr;
    int(LIBUSB_CALL* init)(libusb_context**) = nullptr;
    void(LIBUSB_CALL* exit)(libusb_context*) = nullptr;
    SSIZE_T(LIBUSB_CALL* get_device_list)(libusb_context*, libusb_device***) = nullptr;
    void(LIBUSB_CALL* free_device_list)(libusb_device**, int) = nullptr;
    int(LIBUSB_CALL* get_device_descriptor)(libusb_device*, libusb_device_descriptor*) = nullptr;
    int(LIBUSB_CALL* get_device_speed)(libusb_device*) = nullptr;
    int(LIBUSB_CALL* get_config_descriptor)(libusb_device*, uint8_t, libusb_config_descriptor**) = nullptr;
    void(LIBUSB_CALL* free_config_descriptor)(libusb_config_descriptor*) = nullptr;
    int(LIBUSB_CALL* open)(libusb_device*, libusb_device_handle**) = nullptr;
    void(LIBUSB_CALL* close)(libusb_device_handle*) = nullptr;
    int(LIBUSB_CALL* get_configuration)(libusb_device_handle*, int*) = nullptr;
    int(LIBUSB_CALL* set_configuration)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* claim_interface)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* release_interface)(libusb_device_handle*, int) = nullptr;
    int(LIBUSB_CALL* clear_halt)(libusb_device_handle*, unsigned char) = nullptr;
    int(LIBUSB_CALL* control_transfer)(
        libusb_device_handle*, uint8_t, uint8_t, uint16_t, uint16_t, unsigned char*, uint16_t, unsigned int) = nullptr;
    int(LIBUSB_CALL* bulk_transfer)(
        libusb_device_handle*, unsigned char, unsigned char*, int, int*, unsigned int) = nullptr;
    int(LIBUSB_CALL* get_string_descriptor_ascii)(
        libusb_device_handle*, uint8_t, unsigned char*, int) = nullptr;
    const char*(LIBUSB_CALL* strerror)(int) = nullptr;
};

constexpr uint16_t kAppleVendorId = 0x05AC;
constexpr uint8_t kUsbClassVendorSpec = 0xFF;
constexpr uint8_t kSubClassQuickTimeAv = 0x2A;
constexpr uint8_t kSubClassUsbMux = 0xFE;
constexpr uint8_t kProtocolUsbMux = 0x02;
constexpr uint8_t kEndpointTransferMask = 0x03;
constexpr uint8_t kEndpointTransferBulk = 0x02;
constexpr uint8_t kEndpointDirIn = 0x80;

constexpr int kLibUsbErrIo = -1;
constexpr int kLibUsbErrAccess = -3;
constexpr int kLibUsbErrNoDevice = -4;
constexpr int kLibUsbErrNotFound = -5;
constexpr int kLibUsbErrBusy = -6;
constexpr int kLibUsbErrTimeout = -7;
constexpr int kLibUsbErrPipe = -9;
constexpr int kLibUsbErrNotSupported = -12;

// Exact ABI layout from libusb-win32 lusb0_usb.h (v1.4.0.2, 1-byte packing via pshpack1.h).
// Talking directly to libusb0.dll bypasses libusb-1.0's usbccgp composite classifier so
// UpperFilters=libusb0 on the iOS composite parent works without libusbK.dll or UsbDk.
constexpr size_t kLibUsb0PathMax = 512;
constexpr int kLibUsb0ErrIo = -5;
constexpr int kLibUsb0ErrAccess = -13;
constexpr int kLibUsb0ErrBusy = -16;
constexpr int kLibUsb0ErrNoDev = -19;
constexpr int kLibUsb0ErrInval = -22;
constexpr int kLibUsb0ErrPipe = -32;
constexpr int kLibUsb0ErrTimeout = -116;
constexpr int kLibUsb0ErrTimeoutUcrt = -138;

struct LibUsb0DevHandle;
struct LibUsb0Bus;

#pragma pack(push, 1)
struct LibUsb0EndpointDescriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
    uint8_t bRefresh;
    uint8_t bSynchAddress;
    unsigned char* extra;
    int extralen;
};

struct LibUsb0InterfaceDescriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bInterfaceNumber;
    uint8_t bAlternateSetting;
    uint8_t bNumEndpoints;
    uint8_t bInterfaceClass;
    uint8_t bInterfaceSubClass;
    uint8_t bInterfaceProtocol;
    uint8_t iInterface;
    LibUsb0EndpointDescriptor* endpoint;
    unsigned char* extra;
    int extralen;
};

struct LibUsb0Interface {
    LibUsb0InterfaceDescriptor* altsetting;
    int num_altsetting;
};

struct LibUsb0ConfigDescriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces;
    uint8_t bConfigurationValue;
    uint8_t iConfiguration;
    uint8_t bmAttributes;
    uint8_t MaxPower;
    LibUsb0Interface* interface;
    unsigned char* extra;
    int extralen;
};

struct LibUsb0DeviceDescriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t bcdUSB;
    uint8_t bDeviceClass;
    uint8_t bDeviceSubClass;
    uint8_t bDeviceProtocol;
    uint8_t bMaxPacketSize0;
    uint16_t idVendor;
    uint16_t idProduct;
    uint16_t bcdDevice;
    uint8_t iManufacturer;
    uint8_t iProduct;
    uint8_t iSerialNumber;
    uint8_t bNumConfigurations;
};

struct LibUsb0Device {
    LibUsb0Device* next;
    LibUsb0Device* prev;
    char filename[kLibUsb0PathMax];
    LibUsb0Bus* bus;
    LibUsb0DeviceDescriptor descriptor;
    LibUsb0ConfigDescriptor* config;
    void* dev;
    uint8_t devnum;
    uint8_t num_children;
    LibUsb0Device** children;
};

struct LibUsb0Bus {
    LibUsb0Bus* next;
    LibUsb0Bus* prev;
    char dirname[kLibUsb0PathMax];
    LibUsb0Device* devices;
    unsigned long location;
    LibUsb0Device* root_dev;
};
#pragma pack(pop)

static_assert(sizeof(LibUsb0DeviceDescriptor) == 18, "LibUsb0DeviceDescriptor ABI mismatch");

struct LibUsb0Api {
    HMODULE dll = nullptr;
    bool initialized = false;
    void (*init)(void) = nullptr;
    int (*find_busses)(void) = nullptr;
    int (*find_devices)(void) = nullptr;
    LibUsb0Bus* (*get_busses)(void) = nullptr;
    LibUsb0DevHandle* (*open)(LibUsb0Device*) = nullptr;
    int (*close)(LibUsb0DevHandle*) = nullptr;
    int (*set_configuration)(LibUsb0DevHandle*, int) = nullptr;
    int (*claim_interface)(LibUsb0DevHandle*, int) = nullptr;
    int (*release_interface)(LibUsb0DevHandle*, int) = nullptr;
    int (*clear_halt)(LibUsb0DevHandle*, unsigned int) = nullptr;
    int (*control_msg)(LibUsb0DevHandle*, int, int, int, int, char*, int, int) = nullptr;
    int (*bulk_read)(LibUsb0DevHandle*, int, char*, int, int) = nullptr;
    int (*bulk_write)(LibUsb0DevHandle*, int, char*, int, int) = nullptr;
    int (*get_string_simple)(LibUsb0DevHandle*, int, char*, size_t) = nullptr;
    char* (*strerror)(void) = nullptr;

    bool Ready() const { return dll != nullptr && initialized; }
};

bool IsLibUsb0Timeout(int rc) {
    return rc == kLibUsb0ErrTimeout || rc == kLibUsb0ErrTimeoutUcrt;
}

const char* SafeLibUsb0Error(const LibUsb0Api& api0) {
    if (!api0.strerror) return "libusb0 error";
    const char* s = api0.strerror();
    return (s && s[0] != '\0') ? s : "libusb0 error";
}

UsbLinkSpeed ConvertRawLibUsbSpeed(int raw_speed, uint16_t bcd_usb) {
    if (raw_speed >= 1 && raw_speed <= 6) {
        return static_cast<UsbLinkSpeed>(raw_speed);
    }
    // Fallback heuristic from negotiated USB descriptor version if hub speed query returned 0
    if (bcd_usb >= 0x0310) return UsbLinkSpeed::SuperPlus_10Gbps;
    if (bcd_usb >= 0x0300) return UsbLinkSpeed::Super_5Gbps;
    if (bcd_usb >= 0x0200) return UsbLinkSpeed::High_480Mbps;
    if (bcd_usb >= 0x0110) return UsbLinkSpeed::Full_12Mbps;
    return UsbLinkSpeed::Unknown;
}

struct QtInterfaceMatch {
    bool found_qt = false;
    int qt_config_value = -1;
    int qt_interface_number = -1;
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
};

uint16_t SanitizeBulkMaxPacket(uint16_t raw_mps) {
    uint16_t mps = static_cast<uint16_t>(raw_mps & 0x07FFU);
    if (mps == 64U || mps == 512U || mps == 1024U) {
        return mps;
    }
    return 512U;
}

QtInterfaceMatch InspectDeviceConfigs(LibUsbApi& api, libusb_device* dev, const libusb_device_descriptor& desc) {
    QtInterfaceMatch m;
    for (uint8_t c = 0; c < desc.bNumConfigurations; ++c) {
        libusb_config_descriptor* cfg = nullptr;
        if (api.get_config_descriptor(dev, c, &cfg) != 0 || !cfg) {
            continue;
        }
        bool has_qt_in_cfg = false;
        bool has_mux_in_cfg = false;
        int mux_intf = -1;
        uint8_t mux_in = 0, mux_out = 0;
        uint16_t mux_out_mps = 512;

        for (uint8_t i = 0; i < cfg->bNumInterfaces; ++i) {
            const auto& iface = cfg->interface[i];
            for (int a = 0; a < iface.num_altsetting; ++a) {
                const auto& alt = iface.altsetting[a];
                if (alt.bInterfaceClass == kUsbClassVendorSpec &&
                    alt.bInterfaceSubClass == kSubClassUsbMux &&
                    (alt.bInterfaceProtocol == kProtocolUsbMux || mux_intf < 0)) {
                    uint8_t ep_in = 0, ep_out = 0;
                    uint16_t ep_out_mps = 512;
                    for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                        const auto& ep = alt.endpoint[e];
                        if ((ep.bmAttributes & kEndpointTransferMask) == kEndpointTransferBulk) {
                            if ((ep.bEndpointAddress & kEndpointDirIn) != 0) {
                                ep_in = ep.bEndpointAddress;
                            } else {
                                ep_out = ep.bEndpointAddress;
                                ep_out_mps = SanitizeBulkMaxPacket(ep.wMaxPacketSize);
                            }
                        }
                    }
                    has_mux_in_cfg = true;
                    if (ep_in != 0 && ep_out != 0) {
                        mux_intf = alt.bInterfaceNumber;
                        mux_in = ep_in;
                        mux_out = ep_out;
                        mux_out_mps = ep_out_mps;
                    }
                }
                if (alt.bInterfaceClass == kUsbClassVendorSpec && alt.bInterfaceSubClass == kSubClassQuickTimeAv) {
                    uint8_t ep_in = 0, ep_out = 0;
                    for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                        const auto& ep = alt.endpoint[e];
                        if ((ep.bmAttributes & kEndpointTransferMask) == kEndpointTransferBulk) {
                            if ((ep.bEndpointAddress & kEndpointDirIn) != 0) {
                                ep_in = ep.bEndpointAddress;
                            } else {
                                ep_out = ep.bEndpointAddress;
                            }
                        }
                    }
                    if (ep_in != 0 && ep_out != 0) {
                        m.found_qt = true;
                        m.qt_config_value = cfg->bConfigurationValue;
                        m.qt_interface_number = alt.bInterfaceNumber;
                        m.bulk_in_ep = ep_in;
                        m.bulk_out_ep = ep_out;
                        has_qt_in_cfg = true;
                    }
                }
            }
        }
        if (has_qt_in_cfg && mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
            m.found_qt_usbmux = true;
            m.qt_usbmux_interface_number = mux_intf;
            m.qt_usbmux_in_ep = mux_in;
            m.qt_usbmux_out_ep = mux_out;
            m.qt_usbmux_out_max_pkt = mux_out_mps;
        }
        if (has_mux_in_cfg && !has_qt_in_cfg) {
            m.usbmux_config_value = cfg->bConfigurationValue;
            if (mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
                m.found_usbmux = true;
                m.usbmux_interface_number = mux_intf;
                m.usbmux_in_ep = mux_in;
                m.usbmux_out_ep = mux_out;
                m.usbmux_out_max_pkt = mux_out_mps;
            }
        }
        api.free_config_descriptor(cfg);
    }
    return m;
}

bool SleepCancellableMs(uint32_t total_ms, const std::atomic<bool>* stop_flag) {
    constexpr uint32_t kStepMs = 50;
    uint32_t elapsed = 0;
    while (elapsed < total_ms) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            return false;
        }
        uint32_t slice = (total_ms - elapsed < kStepMs) ? (total_ms - elapsed) : kStepMs;
        std::this_thread::sleep_for(std::chrono::milliseconds(slice));
        elapsed += slice;
    }
    return !(stop_flag && stop_flag->load(std::memory_order_acquire));
}

// Ephemeral standalone pairing helper (libusb-1.0 backend):
// ONLY invoked when Apple Mobile Device Service / Apple Devices daemon is NOT running!
// Claims usbmux (0xFE/0x02) briefly, verifies or establishes Trust PairRecord (+ TLS session),
// and ALWAYS releases the interface before returning.
StandalonePairOutcome RunEphemeralStandaloneUsbPairing(
    LibUsbApi& api,
    libusb_device_handle* h,
    int target_config_value,
    int mux_interface_number,
    uint8_t mux_in_ep,
    uint8_t mux_out_ep,
    uint16_t mux_out_max_pkt,
    bool ensure_config,
    std::string_view serial_udid,
    const std::atomic<bool>* stop_flag,
    const std::function<void(std::string_view)>& on_log,
    std::string* out_error) {
    if (mux_interface_number < 0 || mux_in_ep == 0 || mux_out_ep == 0) {
        if (out_error) *out_error = "iOS device did not expose a standard usbmux (0xFE/0x02) interface.";
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    if (ensure_config) {
        int cur_cfg = -1;
        if (api.get_configuration(h, &cur_cfg) != 0 || cur_cfg != target_config_value) {
            int set_rc = api.set_configuration(h, target_config_value);
            if (set_rc != 0) {
                if (set_rc == kLibUsbErrBusy || set_rc == kLibUsbErrAccess) {
                    return StandalonePairOutcome::SkippedAppleService;
                }
                if (out_error) {
                    const char* sname = api.strerror ? api.strerror(set_rc) : "set_configuration error";
                    *out_error = "Standalone pairing set_configuration(" +
                                 std::to_string(target_config_value) + ") failed (" + sname + ").";
                }
                return StandalonePairOutcome::UsbOrProtocolError;
            }
        }
    }

    int claim_rc = api.claim_interface(h, mux_interface_number);
    if (claim_rc != 0) {
        if (claim_rc == kLibUsbErrBusy || claim_rc == kLibUsbErrAccess) {
            if (on_log) {
                on_log("[Pair] usbmux interface is already managed by an active host service; yielding cleanly.");
            }
            return StandalonePairOutcome::SkippedAppleService;
        }
        if (out_error) {
            const char* sname = api.strerror ? api.strerror(claim_rc) : "claim error";
            *out_error = "Standalone pairing claim_interface(" +
                         std::to_string(mux_interface_number) + ") failed (" + sname + ").";
        }
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    api.clear_halt(h, mux_in_ep);
    api.clear_halt(h, mux_out_ep);

    const uint16_t zlp_mod = SanitizeBulkMaxPacket(mux_out_max_pkt);
    UsbmuxRawIoCallbacks callbacks;
    callbacks.bulk_write = [&api, h, ep_out = mux_out_ep, zlp_mod](std::span<const uint8_t> pkt) -> bool {
        size_t off = 0;
        while (off < pkt.size()) {
            int xfer = 0;
            int rc = api.bulk_transfer(
                h,
                ep_out,
                const_cast<unsigned char*>(pkt.data() + off),
                static_cast<int>(pkt.size() - off),
                &xfer,
                1000);
            if (rc == kLibUsbErrPipe && api.clear_halt(h, ep_out) == 0) {
                rc = api.bulk_transfer(
                    h,
                    ep_out,
                    const_cast<unsigned char*>(pkt.data() + off),
                    static_cast<int>(pkt.size() - off),
                    &xfer,
                    1000);
            }
            if (rc != 0 || xfer <= 0) {
                return false;
            }
            off += static_cast<size_t>(xfer);
        }
        // Per Apple usbmux USB framing: send Zero-Length Packet (ZLP) when transfer is an exact multiple of wMaxPacketSize
        if (!pkt.empty() && (pkt.size() % zlp_mod) == 0U) {
            unsigned char zlp = 0;
            int dummy_xfer = 0;
            api.bulk_transfer(h, ep_out, &zlp, 0, &dummy_xfer, 250);
        }
        return true;
    };

    callbacks.bulk_read = [&api, h, ep_in = mux_in_ep](
                              uint8_t* buf, size_t max_len, uint32_t timeout_ms) -> int {
        int xfer = 0;
        int rc = api.bulk_transfer(h, ep_in, buf, static_cast<int>(max_len), &xfer, timeout_ms);
        if (rc == 0) {
            return xfer;
        }
        if (rc == kLibUsbErrTimeout) {
            return (xfer > 0) ? xfer : 0;
        }
        if (rc == kLibUsbErrPipe && api.clear_halt(h, ep_in) == 0) {
            return 0;
        }
        return -1;
    };

    StandalonePairOutcome outcome = StandalonePairOutcome::UsbOrProtocolError;
    {
        UsbmuxLockdownClient mux_client(std::move(callbacks));
        if (mux_client.InitializeMuxVersion(stop_flag, out_error)) {
            outcome = RunLockdownTrustHandshake(mux_client, serial_udid, stop_flag, on_log, out_error);
        } else if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            outcome = StandalonePairOutcome::Cancelled;
        }
    }

    api.release_interface(h, mux_interface_number);
    return outcome;
}

QtInterfaceMatch InspectDeviceConfigs0(const LibUsb0Device* dev) {
    QtInterfaceMatch m;
    if (!dev || !dev->config) {
        return m;
    }
    for (uint8_t c = 0; c < dev->descriptor.bNumConfigurations; ++c) {
        const auto& cfg = dev->config[c];
        if (!cfg.interface) {
            continue;
        }
        bool has_qt_in_cfg = false;
        bool has_mux_in_cfg = false;
        int mux_intf = -1;
        uint8_t mux_in = 0, mux_out = 0;
        uint16_t mux_out_mps = 512;

        for (uint8_t i = 0; i < cfg.bNumInterfaces; ++i) {
            const auto& iface = cfg.interface[i];
            if (!iface.altsetting) {
                continue;
            }
            for (int a = 0; a < iface.num_altsetting; ++a) {
                const auto& alt = iface.altsetting[a];
                if (alt.bInterfaceClass == kUsbClassVendorSpec &&
                    alt.bInterfaceSubClass == kSubClassUsbMux &&
                    (alt.bInterfaceProtocol == kProtocolUsbMux || mux_intf < 0)) {
                    uint8_t ep_in = 0, ep_out = 0;
                    uint16_t ep_out_mps = 512;
                    if (alt.endpoint) {
                        for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                            const auto& ep = alt.endpoint[e];
                            if ((ep.bmAttributes & kEndpointTransferMask) == kEndpointTransferBulk) {
                                if ((ep.bEndpointAddress & kEndpointDirIn) != 0) {
                                    ep_in = ep.bEndpointAddress;
                                } else {
                                    ep_out = ep.bEndpointAddress;
                                    ep_out_mps = SanitizeBulkMaxPacket(ep.wMaxPacketSize);
                                }
                            }
                        }
                    }
                    has_mux_in_cfg = true;
                    if (ep_in != 0 && ep_out != 0) {
                        mux_intf = alt.bInterfaceNumber;
                        mux_in = ep_in;
                        mux_out = ep_out;
                        mux_out_mps = ep_out_mps;
                    }
                }
                if (alt.bInterfaceClass == kUsbClassVendorSpec && alt.bInterfaceSubClass == kSubClassQuickTimeAv) {
                    uint8_t ep_in = 0, ep_out = 0;
                    if (alt.endpoint) {
                        for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                            const auto& ep = alt.endpoint[e];
                            if ((ep.bmAttributes & kEndpointTransferMask) == kEndpointTransferBulk) {
                                if ((ep.bEndpointAddress & kEndpointDirIn) != 0) {
                                    ep_in = ep.bEndpointAddress;
                                } else {
                                    ep_out = ep.bEndpointAddress;
                                }
                            }
                        }
                    }
                    if (ep_in != 0 && ep_out != 0) {
                        m.found_qt = true;
                        m.qt_config_value = cfg.bConfigurationValue;
                        m.qt_interface_number = alt.bInterfaceNumber;
                        m.bulk_in_ep = ep_in;
                        m.bulk_out_ep = ep_out;
                        has_qt_in_cfg = true;
                    }
                }
            }
        }
        if (has_qt_in_cfg && mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
            m.found_qt_usbmux = true;
            m.qt_usbmux_interface_number = mux_intf;
            m.qt_usbmux_in_ep = mux_in;
            m.qt_usbmux_out_ep = mux_out;
            m.qt_usbmux_out_max_pkt = mux_out_mps;
        }
        if (has_mux_in_cfg && !has_qt_in_cfg) {
            m.usbmux_config_value = cfg.bConfigurationValue;
            if (mux_intf >= 0 && mux_in != 0 && mux_out != 0) {
                m.found_usbmux = true;
                m.usbmux_interface_number = mux_intf;
                m.usbmux_in_ep = mux_in;
                m.usbmux_out_ep = mux_out;
                m.usbmux_out_max_pkt = mux_out_mps;
            }
        }
    }
    return m;
}

StandalonePairOutcome RunEphemeralStandaloneUsbPairing0(
    LibUsb0Api& api0,
    LibUsb0DevHandle* h,
    int target_config_value,
    int mux_interface_number,
    uint8_t mux_in_ep,
    uint8_t mux_out_ep,
    uint16_t mux_out_max_pkt,
    bool ensure_config,
    std::string_view serial_udid,
    const std::atomic<bool>* stop_flag,
    const std::function<void(std::string_view)>& on_log,
    std::string* out_error) {
    if (mux_interface_number < 0 || mux_in_ep == 0 || mux_out_ep == 0) {
        if (out_error) *out_error = "iOS device did not expose a standard usbmux (0xFE/0x02) interface.";
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    if (ensure_config) {
        // libusb0.dll internally skips sending URB_FUNCTION_SELECT_CONFIGURATION when h->config already
        // equals target_config_value, while ensuring h->config > 0 for usb_claim_interface!
        int set_rc = api0.set_configuration(h, target_config_value);
        if (set_rc < 0) {
            if (set_rc == kLibUsb0ErrBusy || set_rc == kLibUsb0ErrAccess) {
                return StandalonePairOutcome::SkippedAppleService;
            }
            if (out_error) {
                *out_error = "Standalone pairing set_configuration(" +
                             std::to_string(target_config_value) + ") failed (" + SafeLibUsb0Error(api0) + ").";
            }
            return StandalonePairOutcome::UsbOrProtocolError;
        }
    }

    int claim_rc = api0.claim_interface(h, mux_interface_number);
    if (claim_rc == kLibUsb0ErrInval) {
        if (api0.set_configuration(h, target_config_value) >= 0) {
            claim_rc = api0.claim_interface(h, mux_interface_number);
        }
    }
    if (claim_rc < 0) {
        if (claim_rc == kLibUsb0ErrBusy || claim_rc == kLibUsb0ErrAccess) {
            if (on_log) {
                on_log("[Pair] usbmux interface is already managed by an active host service; yielding cleanly.");
            }
            return StandalonePairOutcome::SkippedAppleService;
        }
        if (out_error) {
            *out_error = "Standalone pairing claim_interface(" +
                         std::to_string(mux_interface_number) + ") failed (" + SafeLibUsb0Error(api0) + ").";
        }
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    api0.clear_halt(h, mux_in_ep);
    api0.clear_halt(h, mux_out_ep);

    const uint16_t zlp_mod = SanitizeBulkMaxPacket(mux_out_max_pkt);
    UsbmuxRawIoCallbacks callbacks;
    callbacks.bulk_write = [&api0, h, ep_out = mux_out_ep, zlp_mod](std::span<const uint8_t> pkt) -> bool {
        size_t off = 0;
        while (off < pkt.size()) {
            size_t rem = pkt.size() - off;
            int chunk = static_cast<int>(rem > 65536U ? 65536U : rem);
            int rc = api0.bulk_write(
                h,
                ep_out,
                reinterpret_cast<char*>(const_cast<uint8_t*>(pkt.data() + off)),
                chunk,
                1000);
            if ((rc == kLibUsb0ErrPipe || rc == kLibUsb0ErrIo) && api0.clear_halt(h, ep_out) >= 0) {
                rc = api0.bulk_write(
                    h,
                    ep_out,
                    reinterpret_cast<char*>(const_cast<uint8_t*>(pkt.data() + off)),
                    chunk,
                    1000);
            }
            if (rc <= 0) {
                return false;
            }
            off += static_cast<size_t>(rc);
        }
        if (!pkt.empty() && (pkt.size() % zlp_mod) == 0U) {
            char zlp = 0;
            api0.bulk_write(h, ep_out, &zlp, 0, 250);
        }
        return true;
    };

    callbacks.bulk_read = [&api0, h, ep_in = mux_in_ep](
                              uint8_t* buf, size_t max_len, uint32_t timeout_ms) -> int {
        int chunk = static_cast<int>(max_len > 65536U ? 65536U : max_len);
        int rc = api0.bulk_read(h, ep_in, reinterpret_cast<char*>(buf), chunk, static_cast<int>(timeout_ms));
        if (rc >= 0) {
            return rc;
        }
        if (IsLibUsb0Timeout(rc)) {
            return 0;
        }
        if (rc == kLibUsb0ErrPipe && api0.clear_halt(h, ep_in) >= 0) {
            return 0;
        }
        return -1;
    };

    StandalonePairOutcome outcome = StandalonePairOutcome::UsbOrProtocolError;
    {
        UsbmuxLockdownClient mux_client(std::move(callbacks));
        if (mux_client.InitializeMuxVersion(stop_flag, out_error)) {
            outcome = RunLockdownTrustHandshake(mux_client, serial_udid, stop_flag, on_log, out_error);
        } else if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            outcome = StandalonePairOutcome::Cancelled;
        }
    }

    api0.release_interface(h, mux_interface_number);
    return outcome;
}

}  // namespace
#endif

struct UsbIosTransport::Impl {
#ifdef _WIN32
    enum class ActiveBackend { None, LibUsb0, LibUsb1 };

    LibUsb0Api api0;
    LibUsb0DevHandle* handle0 = nullptr;

    LibUsbApi api;
    libusb_context* ctx = nullptr;
    libusb_device_handle* handle = nullptr;

    ActiveBackend active_backend = ActiveBackend::None;
    int claimed_interface = -1;
    int usbmux_config_value = 1;
    uint8_t bulk_in_ep = 0;
    uint8_t bulk_out_ep = 0;
    uint32_t read_timeout_ms = 100;
    uint32_t write_timeout_ms = 500;
    std::atomic<bool> device_disconnected{false};
#endif
};

UsbIosTransport::UsbIosTransport() : impl_(new Impl()) {}

UsbIosTransport::~UsbIosTransport() {
    CloseAndRestoreUsbMux(true);
#ifdef _WIN32
    if (impl_->ctx && impl_->api.exit) {
        impl_->api.exit(impl_->ctx);
        impl_->ctx = nullptr;
    }
    if (impl_->api.dll) {
        FreeLibrary(impl_->api.dll);
        impl_->api.dll = nullptr;
    }
    if (impl_->api0.dll) {
        FreeLibrary(impl_->api0.dll);
        impl_->api0.dll = nullptr;
        impl_->api0.initialized = false;
    }
#endif
    delete impl_;
}

bool UsbIosTransport::IsDeviceDisconnected() const {
#ifdef _WIN32
    return impl_->device_disconnected.load(std::memory_order_acquire);
#else
    return true;
#endif
}

#ifdef _WIN32
namespace {

std::mutex& ProbeMutex() {
    static std::mutex mtx;
    return mtx;
}

std::wstring GetExeDirWithSlash() {
    wchar_t exe_buf[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH * 2 - 1);
    if (n == 0) return {};
    std::wstring dir(exe_buf, n);
    size_t slash = dir.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return {};
    return dir.substr(0, slash + 1);
}

HMODULE LoadBundledLibUsbDll() {
    std::wstring base = GetExeDirWithSlash();
    if (base.empty()) return nullptr;
    std::wstring dll_path = base + L"libusb-1.0.dll";
    return LoadLibraryExW(
        dll_path.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}

HMODULE LoadBundledLibUsb0Dll() {
    std::wstring base = GetExeDirWithSlash();
    if (!base.empty()) {
        std::wstring candidates[2] = {
            base + L"drivers\\libusb0.dll",
            base + L"libusb0.dll",
        };
        for (const auto& path : candidates) {
            HMODULE mod = LoadLibraryExW(
                path.c_str(),
                nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (mod) {
                return mod;
            }
        }
    }
    return LoadLibraryExW(L"libusb0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

}  // namespace
#endif

UsbLinkSpeed UsbIosTransport::ProbeConnectedIosLinkSpeed(uint16_t* out_bcd_usb) {
    if (out_bcd_usb) *out_bcd_usb = 0;
#ifdef _WIN32
    std::lock_guard<std::mutex> probe_lock(ProbeMutex());
    HMODULE dll = LoadBundledLibUsbDll();
    if (!dll) {
        return UsbLinkSpeed::Unknown;
    }

    auto fn_init = reinterpret_cast<int(LIBUSB_CALL*)(libusb_context**)>(GetProcAddress(dll, "libusb_init"));
    auto fn_exit = reinterpret_cast<void(LIBUSB_CALL*)(libusb_context*)>(GetProcAddress(dll, "libusb_exit"));
    auto fn_list = reinterpret_cast<SSIZE_T(LIBUSB_CALL*)(libusb_context*, libusb_device***)>(
        GetProcAddress(dll, "libusb_get_device_list"));
    auto fn_free = reinterpret_cast<void(LIBUSB_CALL*)(libusb_device**, int)>(
        GetProcAddress(dll, "libusb_free_device_list"));
    auto fn_desc = reinterpret_cast<int(LIBUSB_CALL*)(libusb_device*, libusb_device_descriptor*)>(
        GetProcAddress(dll, "libusb_get_device_descriptor"));
    auto fn_speed = reinterpret_cast<int(LIBUSB_CALL*)(libusb_device*)>(
        GetProcAddress(dll, "libusb_get_device_speed"));

    UsbLinkSpeed detected = UsbLinkSpeed::Unknown;
    if (fn_init && fn_exit && fn_list && fn_free && fn_desc) {
        libusb_context* ctx = nullptr;
        if (fn_init(&ctx) == 0 && ctx) {
            libusb_device** list = nullptr;
            SSIZE_T count = fn_list(ctx, &list);
            if (count > 0 && list) {
                for (SSIZE_T i = 0; i < count; ++i) {
                    libusb_device_descriptor desc{};
                    if (fn_desc(list[i], &desc) == 0 &&
                        desc.idVendor == kAppleVendorId && IsAppleIosProductId(desc.idProduct)) {
                        int raw_spd = fn_speed ? fn_speed(list[i]) : 0;
                        detected = ConvertRawLibUsbSpeed(raw_spd, desc.bcdUSB);
                        if (out_bcd_usb) *out_bcd_usb = desc.bcdUSB;
                        break;
                    }
                }
                fn_free(list, 1);
            }
            fn_exit(ctx);
        }
    }
    FreeLibrary(dll);
    return detected;
#else
    return UsbLinkSpeed::Unknown;
#endif
}

bool UsbIosTransport::Initialize(std::string* out_error) {
#ifdef _WIN32
    if (impl_->api0.Ready() || impl_->ctx != nullptr) {
        return true;
    }

    // 1. Load direct libusb0.dll backend (primary path for UpperFilters=libusb0 on usbccgp / usbaapl64).
    if (!impl_->api0.dll) {
        HMODULE dll0 = LoadBundledLibUsb0Dll();
        if (dll0) {
            impl_->api0.dll = dll0;
            bool ok0 = true;
#define LOAD_SYM0(field, name)                                                         \
    impl_->api0.field = reinterpret_cast<decltype(impl_->api0.field)>(                 \
        GetProcAddress(dll0, name));                                                   \
    if (!impl_->api0.field) ok0 = false;

            LOAD_SYM0(init, "usb_init");
            LOAD_SYM0(find_busses, "usb_find_busses");
            LOAD_SYM0(find_devices, "usb_find_devices");
            LOAD_SYM0(get_busses, "usb_get_busses");
            LOAD_SYM0(open, "usb_open");
            LOAD_SYM0(close, "usb_close");
            LOAD_SYM0(set_configuration, "usb_set_configuration");
            LOAD_SYM0(claim_interface, "usb_claim_interface");
            LOAD_SYM0(release_interface, "usb_release_interface");
            LOAD_SYM0(clear_halt, "usb_clear_halt");
            LOAD_SYM0(control_msg, "usb_control_msg");
            LOAD_SYM0(bulk_read, "usb_bulk_read");
            LOAD_SYM0(bulk_write, "usb_bulk_write");
            LOAD_SYM0(get_string_simple, "usb_get_string_simple");
            impl_->api0.strerror = reinterpret_cast<decltype(impl_->api0.strerror)>(
                GetProcAddress(dll0, "usb_strerror"));
#undef LOAD_SYM0
            if (ok0) {
                impl_->api0.init();
                impl_->api0.initialized = true;
            } else {
                FreeLibrary(dll0);
                impl_->api0 = LibUsb0Api{};
            }
        }
    }

    // 2. Load libusb-1.0.dll (used for USB link-speed probing and fallback when UsbDk/WinUSB is installed).
    std::string libusb1_err;
    if (!impl_->ctx) {
        HMODULE dll = LoadBundledLibUsbDll();
        if (!dll) {
            libusb1_err = "Unable to load libusb-1.0.dll from application directory.";
        } else {
            impl_->api.dll = dll;
            bool ok1 = true;
#define LOAD_SYM(field, name)                                                           \
    impl_->api.field = reinterpret_cast<decltype(impl_->api.field)>(                    \
        GetProcAddress(dll, name));                                                     \
    if (!impl_->api.field) {                                                            \
        libusb1_err = std::string("Missing symbol in libusb: ") + name;                 \
        ok1 = false;                                                                    \
    }

            LOAD_SYM(init, "libusb_init");
            LOAD_SYM(exit, "libusb_exit");
            LOAD_SYM(get_device_list, "libusb_get_device_list");
            LOAD_SYM(free_device_list, "libusb_free_device_list");
            LOAD_SYM(get_device_descriptor, "libusb_get_device_descriptor");
            LOAD_SYM(get_config_descriptor, "libusb_get_config_descriptor");
            LOAD_SYM(free_config_descriptor, "libusb_free_config_descriptor");
            LOAD_SYM(open, "libusb_open");
            LOAD_SYM(close, "libusb_close");
            LOAD_SYM(get_configuration, "libusb_get_configuration");
            LOAD_SYM(set_configuration, "libusb_set_configuration");
            LOAD_SYM(claim_interface, "libusb_claim_interface");
            LOAD_SYM(release_interface, "libusb_release_interface");
            LOAD_SYM(clear_halt, "libusb_clear_halt");
            LOAD_SYM(control_transfer, "libusb_control_transfer");
            LOAD_SYM(bulk_transfer, "libusb_bulk_transfer");
            LOAD_SYM(get_string_descriptor_ascii, "libusb_get_string_descriptor_ascii");
            impl_->api.get_device_speed = reinterpret_cast<decltype(impl_->api.get_device_speed)>(
                GetProcAddress(dll, "libusb_get_device_speed"));
            impl_->api.strerror = reinterpret_cast<decltype(impl_->api.strerror)>(
                GetProcAddress(dll, "libusb_strerror"));
#undef LOAD_SYM
            if (ok1) {
                int rc = impl_->api.init(&impl_->ctx);
                if (rc != 0) {
                    libusb1_err = "libusb_init failed with error code " + std::to_string(rc);
                    impl_->ctx = nullptr;
                }
            } else {
                FreeLibrary(dll);
                impl_->api = LibUsbApi{};
            }
        }
    }

    if (!impl_->api0.Ready() && !impl_->ctx) {
        if (out_error) {
            *out_error = libusb1_err.empty()
                             ? "Unable to load drivers\\libusb0.dll or libusb-1.0.dll from application directory."
                             : libusb1_err;
        }
        return false;
    }
    return true;
#else
    if (out_error) {
        *out_error = "UsbIosTransport Windows backend is only active on Windows.";
    }
    return false;
#endif
}

bool UsbIosTransport::OpenAndClaimQuickTimeInterface(
    const UsbTransportConfig& cfg,
    std::string* out_error,
    const std::atomic<bool>* stop_flag) {
#ifdef _WIN32
    CloseAndRestoreUsbMux(true);
    if (!Initialize(out_error)) {
        return false;
    }

    impl_->read_timeout_ms = cfg.read_timeout_ms;
    impl_->write_timeout_ms = cfg.write_timeout_ms;
    impl_->device_disconnected.store(false, std::memory_order_release);

    const bool apple_service_running = IsAppleMobileDeviceServiceRunning();
    bool completed_standalone_pair = false;
    bool verified_valeria_trust = false;
    int standalone_pair_failures = 0;
    int valeria_trust_failures = 0;
    bool sent_hidden_config_request = false;
    bool logged_libusb0_backend = false;
    bool logged_standalone_engine = false;

    for (int attempt = 0; attempt < 30; ++attempt) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            if (out_error) {
                *out_error = "Cancelled by stop request.";
            }
            return false;
        }

        bool found_any_ios = false;
        bool fatal_perm_error = false;
        bool handled_by_libusb0 = false;

        // Primary path: direct libusb0.dll filter backend (works on both usbccgp and usbaapl64 parents).
        if (impl_->api0.Ready()) {
            impl_->api0.find_busses();
            impl_->api0.find_devices();
            LibUsb0Bus* busses = impl_->api0.get_busses();
            for (LibUsb0Bus* bus = busses; bus != nullptr && !handled_by_libusb0 && !fatal_perm_error; bus = bus->next) {
                for (LibUsb0Device* dev = bus->devices; dev != nullptr; dev = dev->next) {
                    if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
                        if (out_error) *out_error = "Cancelled by stop request.";
                        return false;
                    }
                    const auto& desc = dev->descriptor;
                    if (desc.idVendor != kAppleVendorId || !IsAppleIosProductId(desc.idProduct)) {
                        continue;
                    }
                    found_any_ios = true;

                    LibUsb0DevHandle* h = impl_->api0.open(dev);
                    if (!h) {
                        if (out_error && out_error->empty()) {
                            *out_error = std::string("Found iPhone/iPad via libusb0 (VID 05AC), but usb_open failed: ") +
                                         SafeLibUsb0Error(impl_->api0) +
                                         ". Re-plug USB once or run Repair Driver.";
                        }
                        continue;
                    }

                    char serial_buf[128] = {0};
                    std::string serial_str;
                    if (desc.iSerialNumber != 0 &&
                        impl_->api0.get_string_simple(h, desc.iSerialNumber, serial_buf, sizeof(serial_buf) - 1) > 0) {
                        serial_str = serial_buf;
                    }
                    std::string serial_udid = NormalizeUsbSerialToUdid(serial_str);
                    if (!cfg.preferred_udid.empty()) {
                        std::string pref_norm = NormalizeUsbSerialToUdid(cfg.preferred_udid);
                        if (serial_str.find(cfg.preferred_udid) == std::string::npos &&
                            serial_udid.find(pref_norm) == std::string::npos) {
                            impl_->api0.close(h);
                            continue;
                        }
                    }

                    char prod_buf[128] = {0};
                    std::string prod_str = "Apple iOS Device";
                    if (desc.iProduct != 0 &&
                        impl_->api0.get_string_simple(h, desc.iProduct, prod_buf, sizeof(prod_buf) - 1) > 0) {
                        prod_str = prod_buf;
                    }

                    if (!logged_libusb0_backend && cfg.on_status_log) {
                        cfg.on_status_log("[USB] Direct libusb0 filter backend connected (" + prod_str + ").");
                        logged_libusb0_backend = true;
                    }

                    auto match = InspectDeviceConfigs0(dev);
                    if (!match.found_qt) {
                        if (!apple_service_running && !completed_standalone_pair && match.found_usbmux) {
                            if (!logged_standalone_engine && cfg.on_status_log) {
                                cfg.on_status_log(
                                    "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                                logged_standalone_engine = true;
                            }
                            std::string pair_err;
                            StandalonePairOutcome pair_res = RunEphemeralStandaloneUsbPairing0(
                                impl_->api0,
                                h,
                                match.usbmux_config_value,
                                match.usbmux_interface_number,
                                match.usbmux_in_ep,
                                match.usbmux_out_ep,
                                match.usbmux_out_max_pkt,
                                true,
                                serial_udid,
                                stop_flag,
                                cfg.on_status_log,
                                &pair_err);
                            if (pair_res == StandalonePairOutcome::Cancelled) {
                                impl_->api0.close(h);
                                if (out_error) *out_error = "Cancelled by stop request.";
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::UserDeniedTrust ||
                                pair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                                impl_->api0.close(h);
                                if (out_error) *out_error = pair_err;
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::PairedAndVerified ||
                                pair_res == StandalonePairOutcome::SkippedAppleService) {
                                completed_standalone_pair = true;
                            } else {
                                // Never switch an untrusted device into QuickTime mode — retry cleanly or report E301!
                                ++standalone_pair_failures;
                                impl_->api0.close(h);
                                if (standalone_pair_failures >= 3) {
                                    if (out_error) {
                                        *out_error = "Standalone iOS lockdownd pairing failed: " +
                                                     (pair_err.empty() ? std::string("protocol error") : pair_err);
                                    }
                                    fatal_perm_error = true;
                                    break;
                                }
                                if (!pair_err.empty() && cfg.on_status_log) {
                                    cfg.on_status_log("[Pair] Retrying lockdownd trust handshake (" + pair_err + ")...");
                                }
                                handled_by_libusb0 = true;
                                break;
                            }
                        }

                        if (!sent_hidden_config_request) {
                            char dummy[4] = {0};
                            int ctrl_rc = impl_->api0.control_msg(h, 0x40, 0x52, 0x0000, 0x0002, dummy, 0, 1000);
                            if (ctrl_rc == kLibUsb0ErrAccess || ctrl_rc == kLibUsb0ErrBusy) {
                                if (out_error) {
                                    *out_error = "QuickTime hidden-config control_transfer failed (code " +
                                                 std::to_string(ctrl_rc) + ": " + SafeLibUsb0Error(impl_->api0) +
                                                 "). Verify libusb0 UpperFilter permissions and close conflicting USB tools.";
                                }
                                impl_->api0.close(h);
                                fatal_perm_error = true;
                                break;
                            }
                            sent_hidden_config_request = true;
                        }
                        impl_->api0.close(h);
                        handled_by_libusb0 = true;
                        break;  // Wait briefly for USB descriptor re-enumeration before rescanning
                    }

                    int set_rc = impl_->api0.set_configuration(h, match.qt_config_value);
                    if (set_rc < 0) {
                        if (out_error) {
                            *out_error = "libusb0 set_configuration(" + std::to_string(match.qt_config_value) +
                                         ") failed (code " + std::to_string(set_rc) + ": " +
                                         SafeLibUsb0Error(impl_->api0) +
                                         "). Check that libusb0 UpperFilter is installed on the composite parent.";
                        }
                        impl_->api0.close(h);
                        continue;
                    }

                    // After USB re-enumeration into Valeria mode (or if device was already in Valeria mode),
                    // run lockdownd StartSession (+ TLS) on Config 5's usbmux interface so iOS sets
                    // TrustedHostAttached = true for this Valeria USB attachment!
                    if (!apple_service_running && !verified_valeria_trust && match.found_qt_usbmux) {
                        if (!logged_standalone_engine && cfg.on_status_log) {
                            cfg.on_status_log(
                                "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                            logged_standalone_engine = true;
                        }
                        std::string vpair_err;
                        StandalonePairOutcome vpair_res = RunEphemeralStandaloneUsbPairing0(
                            impl_->api0,
                            h,
                            match.qt_config_value,
                            match.qt_usbmux_interface_number,
                            match.qt_usbmux_in_ep,
                            match.qt_usbmux_out_ep,
                            match.qt_usbmux_out_max_pkt,
                            false,
                            serial_udid,
                            stop_flag,
                            completed_standalone_pair ? StandalonePairLogFn{} : cfg.on_status_log,
                            &vpair_err);
                        if (vpair_res == StandalonePairOutcome::Cancelled) {
                            impl_->api0.close(h);
                            if (out_error) *out_error = "Cancelled by stop request.";
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::UserDeniedTrust ||
                            vpair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                            impl_->api0.close(h);
                            if (out_error) *out_error = vpair_err;
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::PairedAndVerified ||
                            vpair_res == StandalonePairOutcome::SkippedAppleService) {
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                        } else {
                            ++valeria_trust_failures;
                            if (valeria_trust_failures < 2) {
                                impl_->api0.close(h);
                                handled_by_libusb0 = true;
                                break;  // Give Valeria lockdownd 300ms to finish booting after re-enumeration
                            }
                            if (!completed_standalone_pair) {
                                impl_->api0.close(h);
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd pairing failed: " +
                                                 (vpair_err.empty() ? std::string("protocol error") : vpair_err);
                                }
                                fatal_perm_error = true;
                                break;
                            }
                            verified_valeria_trust = true;
                        }
                    }

                    int claim_rc = impl_->api0.claim_interface(h, match.qt_interface_number);
                    if (claim_rc == kLibUsb0ErrInval) {
                        if (impl_->api0.set_configuration(h, match.qt_config_value) >= 0) {
                            claim_rc = impl_->api0.claim_interface(h, match.qt_interface_number);
                        }
                    }
                    if (claim_rc < 0) {
                        if (out_error) {
                            *out_error = "libusb0 claim_interface(" + std::to_string(match.qt_interface_number) +
                                         ") failed (code " + std::to_string(claim_rc) + ": " +
                                         SafeLibUsb0Error(impl_->api0) + ").";
                        }
                        impl_->api0.close(h);
                        continue;
                    }

                    impl_->api0.clear_halt(h, match.bulk_in_ep);
                    impl_->api0.clear_halt(h, match.bulk_out_ep);

                    UsbLinkSpeed dev_speed = ProbeConnectedIosLinkSpeed();
                    if (dev_speed == UsbLinkSpeed::Unknown) {
                        dev_speed = ConvertRawLibUsbSpeed(0, desc.bcdUSB);
                    }

                    impl_->handle0 = h;
                    impl_->active_backend = Impl::ActiveBackend::LibUsb0;
                    impl_->claimed_interface = match.qt_interface_number;
                    impl_->usbmux_config_value = match.usbmux_config_value;
                    impl_->bulk_in_ep = match.bulk_in_ep;
                    impl_->bulk_out_ep = match.bulk_out_ep;
                    impl_->device_disconnected.store(false, std::memory_order_release);
                    connected_speed_ = dev_speed;

                    char info[320];
                    std::snprintf(
                        info,
                        sizeof(info),
                        "%s | %s | PID=0x%04X, Serial=%s",
                        prod_str.c_str(),
                        UsbLinkSpeedName(dev_speed),
                        desc.idProduct,
                        serial_udid.empty() ? "N/A" : serial_udid.c_str());
                    device_desc_ = info;
                    return true;
                }
            }
        }

        if (fatal_perm_error) {
            return false;
        }

        // Fallback path: libusb-1.0 backend (e.g. when UsbDk or WinUSB is used instead of libusb0 filter).
        if (!handled_by_libusb0 && impl_->ctx != nullptr) {
            libusb_device** list = nullptr;
            SSIZE_T count = impl_->api.get_device_list(impl_->ctx, &list);
            if (count >= 0 && list) {
                for (SSIZE_T idx = 0; idx < count; ++idx) {
                    if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
                        impl_->api.free_device_list(list, 1);
                        return false;
                    }

                    libusb_device* dev = list[idx];
                    libusb_device_descriptor desc{};
                    if (impl_->api.get_device_descriptor(dev, &desc) != 0) {
                        continue;
                    }
                    if (desc.idVendor != kAppleVendorId || !IsAppleIosProductId(desc.idProduct)) {
                        continue;
                    }
                    found_any_ios = true;

                    int raw_spd = impl_->api.get_device_speed ? impl_->api.get_device_speed(dev) : 0;
                    UsbLinkSpeed dev_speed = ConvertRawLibUsbSpeed(raw_spd, desc.bcdUSB);

                    libusb_device_handle* h = nullptr;
                    int open_rc = impl_->api.open(dev, &h);
                    if (open_rc != 0 || !h) {
                        if (out_error && out_error->empty()) {
                            const char* sname = impl_->api.strerror ? impl_->api.strerror(open_rc) : "open error";
                            if (open_rc == kLibUsbErrNotFound) {
                                *out_error =
                                    "Found iPhone/iPad (VID 05AC), but libusb0 filter device was not exposed and "
                                    "libusb_open failed (code -5: Entity not found). Click Repair Driver and re-plug USB once.";
                            } else {
                                *out_error =
                                    "Found iPhone/iPad (VID 05AC), but libusb_open failed (code " +
                                    std::to_string(open_rc) + ": " + sname +
                                    "). Ensure libusb0 UpperFilter is mounted and re-plug USB once.";
                            }
                        }
                        continue;
                    }

                    unsigned char serial_buf[128] = {0};
                    std::string serial_str;
                    if (desc.iSerialNumber != 0 &&
                        impl_->api.get_string_descriptor_ascii(
                            h, desc.iSerialNumber, serial_buf, sizeof(serial_buf) - 1) > 0) {
                        serial_str = reinterpret_cast<const char*>(serial_buf);
                    }
                    std::string serial_udid = NormalizeUsbSerialToUdid(serial_str);
                    if (!cfg.preferred_udid.empty()) {
                        std::string pref_norm = NormalizeUsbSerialToUdid(cfg.preferred_udid);
                        if (serial_str.find(cfg.preferred_udid) == std::string::npos &&
                            serial_udid.find(pref_norm) == std::string::npos) {
                            impl_->api.close(h);
                            continue;
                        }
                    }

                    unsigned char prod_buf[128] = {0};
                    std::string prod_str = "Apple iOS Device";
                    if (desc.iProduct != 0 &&
                        impl_->api.get_string_descriptor_ascii(
                            h, desc.iProduct, prod_buf, sizeof(prod_buf) - 1) > 0) {
                        prod_str = reinterpret_cast<const char*>(prod_buf);
                    }

                    auto match = InspectDeviceConfigs(impl_->api, dev, desc);
                    if (!match.found_qt) {
                        if (!apple_service_running && !completed_standalone_pair && match.found_usbmux) {
                            if (!logged_standalone_engine && cfg.on_status_log) {
                                cfg.on_status_log(
                                    "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                                logged_standalone_engine = true;
                            }
                            std::string pair_err;
                            StandalonePairOutcome pair_res = RunEphemeralStandaloneUsbPairing(
                                impl_->api,
                                h,
                                match.usbmux_config_value,
                                match.usbmux_interface_number,
                                match.usbmux_in_ep,
                                match.usbmux_out_ep,
                                match.usbmux_out_max_pkt,
                                true,
                                serial_udid,
                                stop_flag,
                                cfg.on_status_log,
                                &pair_err);
                            if (pair_res == StandalonePairOutcome::Cancelled) {
                                impl_->api.close(h);
                                if (out_error) *out_error = "Cancelled by stop request.";
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::UserDeniedTrust ||
                                pair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                                impl_->api.close(h);
                                if (out_error) *out_error = pair_err;
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::PairedAndVerified ||
                                pair_res == StandalonePairOutcome::SkippedAppleService) {
                                completed_standalone_pair = true;
                            } else {
                                ++standalone_pair_failures;
                                impl_->api.close(h);
                                if (standalone_pair_failures >= 3) {
                                    if (out_error) {
                                        *out_error = "Standalone iOS lockdownd pairing failed: " +
                                                     (pair_err.empty() ? std::string("protocol error") : pair_err);
                                    }
                                    fatal_perm_error = true;
                                    break;
                                }
                                if (!pair_err.empty() && cfg.on_status_log) {
                                    cfg.on_status_log("[Pair] Retrying lockdownd trust handshake (" + pair_err + ")...");
                                }
                                break;
                            }
                        }

                        if (!sent_hidden_config_request) {
                            unsigned char dummy[4] = {0};
                            int ctrl_rc = impl_->api.control_transfer(h, 0x40, 0x52, 0x0000, 0x0002, dummy, 0, 1000);
                            if (ctrl_rc == kLibUsbErrAccess || ctrl_rc == kLibUsbErrBusy ||
                                ctrl_rc == kLibUsbErrNotSupported) {
                                if (out_error) {
                                    const char* sname =
                                        impl_->api.strerror ? impl_->api.strerror(ctrl_rc) : "control error";
                                    *out_error = "QuickTime hidden-config control_transfer failed (code " +
                                                 std::to_string(ctrl_rc) + ": " + sname +
                                                 "). Verify libusb0 UpperFilter permissions and close conflicting USB tools.";
                                }
                                impl_->api.close(h);
                                fatal_perm_error = true;
                                break;
                            }
                            sent_hidden_config_request = true;
                        }
                        impl_->api.close(h);
                        break;
                    }

                    int current_cfg = -1;
                    if (impl_->api.get_configuration(h, &current_cfg) != 0 || current_cfg != match.qt_config_value) {
                        int set_rc = impl_->api.set_configuration(h, match.qt_config_value);
                        if (set_rc != 0) {
                            if (out_error) {
                                const char* sname =
                                    impl_->api.strerror ? impl_->api.strerror(set_rc) : "set_configuration error";
                                *out_error = "libusb_set_configuration(" + std::to_string(match.qt_config_value) +
                                             ") failed (code " + std::to_string(set_rc) + ": " + sname +
                                             "). Check that libusb0 UpperFilter is installed on the composite parent.";
                            }
                            impl_->api.close(h);
                            continue;
                        }
                    }

                    if (!apple_service_running && !verified_valeria_trust && match.found_qt_usbmux) {
                        if (!logged_standalone_engine && cfg.on_status_log) {
                            cfg.on_status_log(
                                "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                            logged_standalone_engine = true;
                        }
                        std::string vpair_err;
                        StandalonePairOutcome vpair_res = RunEphemeralStandaloneUsbPairing(
                            impl_->api,
                            h,
                            match.qt_config_value,
                            match.qt_usbmux_interface_number,
                            match.qt_usbmux_in_ep,
                            match.qt_usbmux_out_ep,
                            match.qt_usbmux_out_max_pkt,
                            false,
                            serial_udid,
                            stop_flag,
                            completed_standalone_pair ? StandalonePairLogFn{} : cfg.on_status_log,
                            &vpair_err);
                        if (vpair_res == StandalonePairOutcome::Cancelled) {
                            impl_->api.close(h);
                            if (out_error) *out_error = "Cancelled by stop request.";
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::UserDeniedTrust ||
                            vpair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                            impl_->api.close(h);
                            if (out_error) *out_error = vpair_err;
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::PairedAndVerified ||
                            vpair_res == StandalonePairOutcome::SkippedAppleService) {
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                        } else {
                            ++valeria_trust_failures;
                            if (valeria_trust_failures < 2) {
                                impl_->api.close(h);
                                break;
                            }
                            if (!completed_standalone_pair) {
                                impl_->api.close(h);
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd pairing failed: " +
                                                 (vpair_err.empty() ? std::string("protocol error") : vpair_err);
                                }
                                fatal_perm_error = true;
                                break;
                            }
                            verified_valeria_trust = true;
                        }
                    }

                    int claim_rc = impl_->api.claim_interface(h, match.qt_interface_number);
                    if (claim_rc != 0) {
                        if (out_error) {
                            const char* sname = impl_->api.strerror ? impl_->api.strerror(claim_rc) : "claim error";
                            *out_error = "libusb_claim_interface(" + std::to_string(match.qt_interface_number) +
                                         ") failed (code " + std::to_string(claim_rc) + ": " + sname + ").";
                        }
                        impl_->api.close(h);
                        continue;
                    }

                    impl_->api.clear_halt(h, match.bulk_in_ep);
                    impl_->api.clear_halt(h, match.bulk_out_ep);

                    impl_->handle = h;
                    impl_->active_backend = Impl::ActiveBackend::LibUsb1;
                    impl_->claimed_interface = match.qt_interface_number;
                    impl_->usbmux_config_value = match.usbmux_config_value;
                    impl_->bulk_in_ep = match.bulk_in_ep;
                    impl_->bulk_out_ep = match.bulk_out_ep;
                    impl_->device_disconnected.store(false, std::memory_order_release);
                    connected_speed_ = dev_speed;

                    char info[320];
                    std::snprintf(
                        info,
                        sizeof(info),
                        "%s | %s | PID=0x%04X, Serial=%s",
                        prod_str.c_str(),
                        UsbLinkSpeedName(dev_speed),
                        desc.idProduct,
                        serial_udid.empty() ? "N/A" : serial_udid.c_str());
                    device_desc_ = info;

                    impl_->api.free_device_list(list, 1);
                    return true;
                }

                impl_->api.free_device_list(list, 1);
            }
        }

        if (fatal_perm_error) {
            return false;
        }

        if (!found_any_ios && !sent_hidden_config_request) {
            if (out_error) {
                *out_error = "No iOS USB device (VID 0x05AC) detected. Connect iPhone/iPad via USB and unlock.";
            }
            return false;
        }

        if (!SleepCancellableMs(300, stop_flag)) {
            return false;
        }
    }

    if (out_error && out_error->empty()) {
        *out_error = "Timed out waiting for iOS QuickTime SubClass 0x2A interface after re-enumeration.";
    }
    return false;
#else
    (void)cfg;
    (void)stop_flag;
    if (out_error) *out_error = "Unsupported OS";
    return false;
#endif
}

bool UsbIosTransport::SendBulk(std::span<const uint8_t> data) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(write_mutex_);
    if (data.empty() || impl_->device_disconnected.load(std::memory_order_acquire)) {
        return false;
    }

    if (impl_->active_backend == Impl::ActiveBackend::LibUsb0) {
        if (!impl_->handle0) {
            return false;
        }
        size_t offset = 0;
        while (offset < data.size()) {
            size_t rem = data.size() - offset;
            int chunk = static_cast<int>(rem > 65536U ? 65536U : rem);
            int rc = impl_->api0.bulk_write(
                impl_->handle0,
                impl_->bulk_out_ep,
                reinterpret_cast<char*>(const_cast<uint8_t*>(data.data() + offset)),
                chunk,
                static_cast<int>(impl_->write_timeout_ms));
            if (rc == kLibUsb0ErrPipe) {
                if (impl_->api0.clear_halt(impl_->handle0, impl_->bulk_out_ep) >= 0) {
                    rc = impl_->api0.bulk_write(
                        impl_->handle0,
                        impl_->bulk_out_ep,
                        reinterpret_cast<char*>(const_cast<uint8_t*>(data.data() + offset)),
                        chunk,
                        static_cast<int>(impl_->write_timeout_ms));
                }
            }
            if (rc <= 0) {
                if (rc == kLibUsb0ErrNoDev || rc == kLibUsb0ErrIo || rc == kLibUsb0ErrPipe) {
                    impl_->device_disconnected.store(true, std::memory_order_release);
                }
                return false;
            }
            offset += static_cast<size_t>(rc);
        }
        return true;
    }

    if (!impl_->handle) {
        return false;
    }
    size_t offset = 0;
    while (offset < data.size()) {
        int chunk = static_cast<int>(data.size() - offset);
        int transferred = 0;
        int rc = impl_->api.bulk_transfer(
            impl_->handle,
            impl_->bulk_out_ep,
            const_cast<unsigned char*>(data.data() + offset),
            chunk,
            &transferred,
            impl_->write_timeout_ms);
        if (rc == kLibUsbErrPipe) {
            if (impl_->api.clear_halt(impl_->handle, impl_->bulk_out_ep) == 0) {
                rc = impl_->api.bulk_transfer(
                    impl_->handle,
                    impl_->bulk_out_ep,
                    const_cast<unsigned char*>(data.data() + offset),
                    chunk,
                    &transferred,
                    impl_->write_timeout_ms);
            }
        }
        if (rc != 0 || transferred <= 0) {
            if (rc == kLibUsbErrNoDevice || rc == kLibUsbErrIo || rc == kLibUsbErrPipe) {
                impl_->device_disconnected.store(true, std::memory_order_release);
            }
            return false;
        }
        offset += static_cast<size_t>(transferred);
    }
    return true;
#else
    (void)data;
    return false;
#endif
}

bool UsbIosTransport::RunBulkReadLoop(
    const std::atomic<bool>& stop_flag,
    const OnUsbDataFn& on_data,
    std::string* out_error) {
#ifdef _WIN32
    if (impl_->active_backend == Impl::ActiveBackend::LibUsb0) {
        if (!impl_->handle0) {
            return false;
        }
        constexpr int kLibUsb0ReadBufSize = 64 * 1024;
        std::vector<unsigned char> buf(kLibUsb0ReadBufSize);
        int consecutive_pipe_stalls = 0;

        while (!stop_flag.load(std::memory_order_relaxed)) {
            int rc = impl_->api0.bulk_read(
                impl_->handle0,
                impl_->bulk_in_ep,
                reinterpret_cast<char*>(buf.data()),
                kLibUsb0ReadBufSize,
                static_cast<int>(impl_->read_timeout_ms));

            if (rc > 0) {
                consecutive_pipe_stalls = 0;
                if (on_data && !on_data(std::span<const uint8_t>(buf.data(), static_cast<size_t>(rc)))) {
                    return false;
                }
                continue;
            }
            if (rc == 0 || IsLibUsb0Timeout(rc)) {
                continue;
            }
            if ((rc == kLibUsb0ErrPipe || rc == kLibUsb0ErrIo) && consecutive_pipe_stalls < 2 &&
                !stop_flag.load(std::memory_order_relaxed)) {
                ++consecutive_pipe_stalls;
                if (impl_->api0.clear_halt(impl_->handle0, impl_->bulk_in_ep) >= 0) {
                    continue;
                }
            }
            impl_->device_disconnected.store(true, std::memory_order_release);
            if (out_error) {
                *out_error = std::string("Bulk IN transfer ended (libusb0): ") + SafeLibUsb0Error(impl_->api0) +
                             " (" + std::to_string(rc) + ")";
            }
            return false;
        }
        return true;
    }

    if (!impl_->handle) {
        return false;
    }
    constexpr int kReadBufSize = 256 * 1024;
    std::vector<unsigned char> buf(kReadBufSize);
    int consecutive_pipe_stalls = 0;

    while (!stop_flag.load(std::memory_order_relaxed)) {
        int transferred = 0;
        int rc = impl_->api.bulk_transfer(
            impl_->handle,
            impl_->bulk_in_ep,
            buf.data(),
            kReadBufSize,
            &transferred,
            impl_->read_timeout_ms);

        if (transferred > 0 && on_data) {
            consecutive_pipe_stalls = 0;
            if (!on_data(std::span<const uint8_t>(buf.data(), static_cast<size_t>(transferred)))) {
                return false;
            }
        }
        if (rc == 0 || rc == kLibUsbErrTimeout) {
            if (rc == 0) {
                consecutive_pipe_stalls = 0;
            }
            continue;
        }
        if (rc == kLibUsbErrPipe && consecutive_pipe_stalls < 2 &&
            !stop_flag.load(std::memory_order_relaxed)) {
            ++consecutive_pipe_stalls;
            if (impl_->api.clear_halt(impl_->handle, impl_->bulk_in_ep) == 0) {
                continue;
            }
        }
        impl_->device_disconnected.store(true, std::memory_order_release);
        if (out_error) {
            const char* err_name = impl_->api.strerror ? impl_->api.strerror(rc) : "USB transfer error";
            *out_error = std::string("Bulk IN transfer ended: ") + err_name + " (" + std::to_string(rc) + ")";
        }
        return false;
    }
    return true;
#else
    (void)stop_flag;
    (void)on_data;
    (void)out_error;
    return false;
#endif
}

void UsbIosTransport::CloseAndRestoreUsbMux(bool device_alive) {
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(write_mutex_);
    if (impl_->active_backend == Impl::ActiveBackend::LibUsb0) {
        if (!impl_->handle0) {
            impl_->active_backend = Impl::ActiveBackend::None;
            return;
        }
        if (impl_->claimed_interface >= 0) {
            impl_->api0.release_interface(impl_->handle0, impl_->claimed_interface);
            impl_->claimed_interface = -1;
        }
        const bool can_restore_usb = device_alive && !impl_->device_disconnected.load(std::memory_order_acquire);
        if (can_restore_usb) {
            impl_->api0.set_configuration(impl_->handle0, impl_->usbmux_config_value);
            char dummy[4] = {0};
            impl_->api0.control_msg(impl_->handle0, 0x40, 0x52, 0x0000, 0x0000, dummy, 0, 350);
        }
        impl_->api0.close(impl_->handle0);
        impl_->handle0 = nullptr;
        impl_->active_backend = Impl::ActiveBackend::None;
        impl_->device_disconnected.store(false, std::memory_order_release);
        device_desc_.clear();
        connected_speed_ = UsbLinkSpeed::Unknown;
        return;
    }

    if (!impl_->handle) {
        impl_->active_backend = Impl::ActiveBackend::None;
        return;
    }
    if (impl_->claimed_interface >= 0) {
        impl_->api.release_interface(impl_->handle, impl_->claimed_interface);
        impl_->claimed_interface = -1;
    }
    const bool can_restore_usb = device_alive && !impl_->device_disconnected.load(std::memory_order_acquire);
    if (can_restore_usb) {
        // Restore standard USBMux configuration FIRST while the device is still attached on the bus so
        // xHCI tears down Config 5/6 Bulk endpoints cleanly, then request iOS to hide QuickTime config.
        impl_->api.set_configuration(impl_->handle, impl_->usbmux_config_value);
        unsigned char dummy[4] = {0};
        impl_->api.control_transfer(impl_->handle, 0x40, 0x52, 0x0000, 0x0000, dummy, 0, 350);
    }

    impl_->api.close(impl_->handle);
    impl_->handle = nullptr;
    impl_->active_backend = Impl::ActiveBackend::None;
    impl_->device_disconnected.store(false, std::memory_order_release);
    device_desc_.clear();
    connected_speed_ = UsbLinkSpeed::Unknown;
#else
    (void)device_alive;
#endif
}

}  // namespace ios_vcam

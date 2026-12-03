#include "ios_vcam/diagnostics.h"
#include "ios_vcam/ios_standalone_pair.h"
#include "ios_vcam/usb_ios_transport.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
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
    int (*set_altinterface)(LibUsb0DevHandle*, int) = nullptr;
    int (*claim_interface)(LibUsb0DevHandle*, int) = nullptr;
    int (*release_interface)(LibUsb0DevHandle*, int) = nullptr;
    int (*clear_halt)(LibUsb0DevHandle*, unsigned int) = nullptr;
    int (*control_msg)(LibUsb0DevHandle*, int, int, int, int, char*, int, int) = nullptr;
    int (*bulk_read)(LibUsb0DevHandle*, int, char*, int, int) = nullptr;
    int (*bulk_write)(LibUsb0DevHandle*, int, char*, int, int) = nullptr;
    int (*bulk_setup_async)(LibUsb0DevHandle*, void**, unsigned char) = nullptr;
    int (*submit_async)(void*, char*, int) = nullptr;
    int (*reap_async_nocancel)(void*, int) = nullptr;
    int (*cancel_async)(void*) = nullptr;
    int (*free_async)(void**) = nullptr;
    int (*get_string_simple)(LibUsb0DevHandle*, int, char*, size_t) = nullptr;
    char* (*strerror)(void) = nullptr;

    bool Ready() const { return dll != nullptr && initialized; }
    bool HasAsync() const {
        return bulk_setup_async && submit_async && reap_async_nocancel && cancel_async && free_async;
    }
};

bool IsLibUsb0Timeout(int rc) {
    return rc == kLibUsb0ErrTimeout || rc == kLibUsb0ErrTimeoutUcrt;
}

const char* SafeLibUsb0Error(const LibUsb0Api& api0) {
    if (!api0.strerror) return "libusb0 error";
    const char* s = api0.strerror();
    return (s && s[0] != '\0') ? s : "libusb0 error";
}

// Persistent non-canceling async Bulk IN reader for libusb0.dll.
// CRITICAL: Synchronous usb_bulk_read() in libusb0.dll calls _usb_cancel_io() ->
// LIBUSB_IOCTL_ABORT_ENDPOINT + LIBUSB_IOCTL_RESET_ENDPOINT on EVERY timeout!
// LIBUSB_IOCTL_RESET_ENDPOINT resets the Windows xHCI host controller's USB 2.0 Bulk Data Toggle
// back to DATA0 without notifying the iOS device, causing xHCI hardware to silently ACK and drop
// the next DATA1 packet (such as SYNC CWPA right after PING!).
// Using usb_reap_async_nocancel() keeps the URB armed in the kernel across timeouts with zero
// ABORT_ENDPOINT / RESET_ENDPOINT calls and 100% intact DATA0/DATA1 toggle synchronization.
class LibUsb0AsyncBulkReader {
public:
    LibUsb0AsyncBulkReader(LibUsb0Api& api0, LibUsb0DevHandle* h, uint8_t ep_in, size_t buf_size)
        : api0_(api0), h_(h), ep_in_(ep_in), buf_(buf_size > 0 ? buf_size : 16384U, 0) {}

    ~LibUsb0AsyncBulkReader() { Stop(); }

    LibUsb0AsyncBulkReader(const LibUsb0AsyncBulkReader&) = delete;
    LibUsb0AsyncBulkReader& operator=(const LibUsb0AsyncBulkReader&) = delete;

    // Returns >0 bytes read, 0 on timeout/ZLP, or <0 on fatal USB error.
    int ReadSome(uint8_t* dst, size_t max_len, uint32_t timeout_ms) {
        if (!h_ || max_len == 0) {
            return -1;
        }
        if (!api0_.HasAsync()) {
            int chunk = static_cast<int>(max_len > 65536U ? 65536U : max_len);
            int rc = api0_.bulk_read(h_, ep_in_, reinterpret_cast<char*>(dst), chunk, static_cast<int>(timeout_ms));
            if (rc >= 0) return rc;
            if (IsLibUsb0Timeout(rc)) return 0;
            return rc;
        }

        if (!ctx_) {
            if (api0_.bulk_setup_async(h_, &ctx_, ep_in_) < 0 || !ctx_) {
                ctx_ = nullptr;
                return -1;
            }
        }

        if (!armed_) {
            int req_sz = static_cast<int>(buf_.size() < max_len ? buf_.size() : max_len);
            int sub_rc = api0_.submit_async(ctx_, buf_.data(), req_sz);
            if (sub_rc == kLibUsb0ErrPipe && api0_.clear_halt(h_, ep_in_) >= 0) {
                sub_rc = api0_.submit_async(ctx_, buf_.data(), req_sz);
            }
            if (sub_rc < 0) {
                return sub_rc;
            }
            armed_ = true;
        }

        int rc = api0_.reap_async_nocancel(ctx_, static_cast<int>(timeout_ms));
        if (rc > 0) {
            armed_ = false;
            size_t copy_n = static_cast<size_t>(rc) <= max_len ? static_cast<size_t>(rc) : max_len;
            std::memcpy(dst, buf_.data(), copy_n);
            return static_cast<int>(copy_n);
        }
        if (rc == 0) {
            armed_ = false;
            return 0;
        }
        if (IsLibUsb0Timeout(rc)) {
            // Leave armed_ = true! The URB stays live in xHCI without resetting endpoint toggle.
            return 0;
        }
        armed_ = false;
        if (rc == kLibUsb0ErrPipe && api0_.clear_halt(h_, ep_in_) >= 0) {
            return 0;
        }
        return rc;
    }

    void Stop() {
        if (ctx_) {
            if (armed_) {
                api0_.cancel_async(ctx_);
                armed_ = false;
            }
            api0_.free_async(&ctx_);
            ctx_ = nullptr;
        }
    }

private:
    LibUsb0Api& api0_;
    LibUsb0DevHandle* h_ = nullptr;
    uint8_t ep_in_ = 0;
    void* ctx_ = nullptr;
    std::vector<char> buf_;
    bool armed_ = false;
};

// Sends standard USB CLEAR_FEATURE(ENDPOINT_HALT) (bmRequestType=0x02, bRequest=0x01, wValue=0)
// over the physical USB bus to wake up the iOS Valeria endpoint and synchronize DATA0 on both sides.
void ClearEndpointHaltWire0(
    LibUsb0Api& api0,
    LibUsb0DevHandle* h,
    uint8_t ep_in,
    uint8_t ep_out,
    int* out_rc_in = nullptr,
    int* out_rc_out = nullptr) {
    if (!h) return;
    api0.clear_halt(h, ep_in);
    api0.clear_halt(h, ep_out);
    char dummy[4] = {0};
    int r_in = api0.control_msg(h, 0x02, 0x01, 0x0000, static_cast<int>(ep_in), dummy, 0, 1000);
    int r_out = api0.control_msg(h, 0x02, 0x01, 0x0000, static_cast<int>(ep_out), dummy, 0, 1000);
    if (out_rc_in) *out_rc_in = r_in;
    if (out_rc_out) *out_rc_out = r_out;
}

void ClearEndpointHaltWire1(LibUsbApi& api, libusb_device_handle* h, uint8_t ep_in, uint8_t ep_out) {
    if (!h) return;
    api.clear_halt(h, ep_in);
    api.clear_halt(h, ep_out);
    unsigned char dummy[4] = {0};
    api.control_transfer(h, 0x02, 0x01, 0x0000, static_cast<uint16_t>(ep_in), dummy, 0, 1000);
    api.control_transfer(h, 0x02, 0x01, 0x0000, static_cast<uint16_t>(ep_out), dummy, 0, 1000);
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

using QtInterfaceMatch = QtUsbConfigMatch;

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
                                if (ep_in == 0) ep_in = ep.bEndpointAddress;
                            } else {
                                if (ep_out == 0) {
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
                    for (uint8_t e = 0; e < alt.bNumEndpoints; ++e) {
                        const auto& ep = alt.endpoint[e];
                        if ((ep.bmAttributes & kEndpointTransferMask) == kEndpointTransferBulk) {
                            if ((ep.bEndpointAddress & kEndpointDirIn) != 0) {
                                if (ep_in == 0) ep_in = ep.bEndpointAddress;
                            } else {
                                if (ep_out == 0) ep_out = ep.bEndpointAddress;
                            }
                        }
                    }
                    if (ep_in != 0 && ep_out != 0 && !has_qt_in_cfg) {
                        m.found_qt = true;
                        m.qt_config_value = cfg->bConfigurationValue;
                        m.qt_interface_number = alt.bInterfaceNumber;
                        m.qt_alt_setting = alt.bAlternateSetting;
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

// Standalone pairing helper (libusb-1.0 backend):
// ONLY invoked when Apple Mobile Device Service / Apple Devices daemon is NOT running!
// If keep_claimed_on_success is true and outcome is PairedAndVerified, leaves mux_interface_number
// claimed on h so the caller can keep Config 5's usbmux interface active during Valeria streaming.
StandalonePairOutcome RunEphemeralStandaloneUsbPairing(
    LibUsbApi& api,
    libusb_device_handle* h,
    int target_config_value,
    int mux_interface_number,
    uint8_t mux_in_ep,
    uint8_t mux_out_ep,
    uint16_t mux_out_max_pkt,
    bool ensure_config,
    bool keep_claimed_on_success,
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

    ClearEndpointHaltWire1(api, h, mux_in_ep, mux_out_ep);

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

    if (!(keep_claimed_on_success && outcome == StandalonePairOutcome::PairedAndVerified)) {
        api.release_interface(h, mux_interface_number);
    }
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
                                    if (ep_in == 0) ep_in = ep.bEndpointAddress;
                                } else {
                                    if (ep_out == 0) {
                                        ep_out = ep.bEndpointAddress;
                                        ep_out_mps = SanitizeBulkMaxPacket(ep.wMaxPacketSize);
                                    }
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
                                    if (ep_in == 0) ep_in = ep.bEndpointAddress;
                                } else {
                                    if (ep_out == 0) ep_out = ep.bEndpointAddress;
                                }
                            }
                        }
                    }
                    if (ep_in != 0 && ep_out != 0 && !has_qt_in_cfg) {
                        m.found_qt = true;
                        m.qt_config_value = cfg.bConfigurationValue;
                        m.qt_interface_number = alt.bInterfaceNumber;
                        m.qt_alt_setting = alt.bAlternateSetting;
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
    m.live_num_configs = dev->descriptor.bNumConfigurations;
    return m;
}

// Queries the LIVE USB_DEVICE_DESCRIPTOR and USB_CONFIGURATION_DESCRIPTORs directly via
// GET_DESCRIPTOR (0x80, 0x06) on the open kernel handle h.
// Why this is critical on Windows libusb-win32:
// When an iPad/iPhone re-enumerates after 0x52 at the same filter slot (e.g. \\.\libusb0-0001--0x05ac-0x12ab),
// libusb0.dll's usb_find_devices() matches strcmp(dev->filename, ndev->filename) == 0, discards ndev,
// and keeps the stale 4-configuration dev->config cached in process memory forever!
QtInterfaceMatch InspectLiveDeviceConfigs0(
    LibUsb0Api& api0,
    LibUsb0DevHandle* h,
    const LibUsb0Device* dev) {
    if (!h) {
        return InspectDeviceConfigs0(dev);
    }
    uint8_t dev_desc[18] = {0};
    int drc = api0.control_msg(h, 0x80, 0x06, 0x0100, 0, reinterpret_cast<char*>(dev_desc), 18, 1000);
    if (drc < 18 || dev_desc[1] != 0x01U || dev_desc[17] == 0U || dev_desc[17] > 16U) {
        return InspectDeviceConfigs0(dev);
    }

    QtInterfaceMatch m;
    m.live_num_configs = dev_desc[17];
    int parsed_any = 0;
    for (uint8_t c = 0; c < m.live_num_configs; ++c) {
        uint8_t hdr[9] = {0};
        int hrc = api0.control_msg(
            h, 0x80, 0x06, static_cast<int>(0x0200U | c), 0, reinterpret_cast<char*>(hdr), 9, 1000);
        if (hrc < 9 || hdr[1] != 0x02U) {
            continue;
        }
        uint16_t total_len = static_cast<uint16_t>(hdr[2] | (static_cast<uint16_t>(hdr[3]) << 8));
        if (total_len < 9U || total_len > 8192U) {
            continue;
        }
        std::vector<uint8_t> raw(total_len, 0);
        int crc = api0.control_msg(
            h,
            0x80,
            0x06,
            static_cast<int>(0x0200U | c),
            0,
            reinterpret_cast<char*>(raw.data()),
            static_cast<int>(total_len),
            1000);
        if (crc < 9) {
            continue;
        }
        if (static_cast<size_t>(crc) < raw.size()) {
            raw.resize(static_cast<size_t>(crc));
        }
        if (AccumulateRawUsbConfigDescriptor(raw, m)) {
            ++parsed_any;
        }
    }

    if (parsed_any == 0) {
        auto fb = InspectDeviceConfigs0(dev);
        fb.live_num_configs = m.live_num_configs;
        return fb;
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
    std::unique_ptr<LibUsb0AsyncBulkReader>* out_keepalive_reader,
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

    ClearEndpointHaltWire0(api0, h, mux_in_ep, mux_out_ep);

    auto async_reader = std::make_unique<LibUsb0AsyncBulkReader>(api0, h, mux_in_ep, 16384U);
    LibUsb0AsyncBulkReader* reader_ptr = async_reader.get();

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

    callbacks.bulk_read = [reader_ptr](
                              uint8_t* buf, size_t max_len, uint32_t timeout_ms) -> int {
        int rc = reader_ptr->ReadSome(buf, max_len, timeout_ms);
        return (rc >= 0) ? rc : -1;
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

    if (out_keepalive_reader != nullptr && outcome == StandalonePairOutcome::PairedAndVerified) {
        // Hand off the claimed interface and live non-canceling async reader to the caller's keepalive thread!
        *out_keepalive_reader = std::move(async_reader);
        return outcome;
    }

    async_reader->Stop();
    async_reader.reset();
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
    LibUsb0DevHandle* mux_handle0 = nullptr;

    LibUsbApi api;
    libusb_context* ctx = nullptr;
    libusb_device_handle* handle = nullptr;
    libusb_device_handle* mux_handle = nullptr;

    int mux_claimed_interface = -1;
    std::atomic<bool> mux_keepalive_stop{false};
    std::atomic<bool> mux_keepalive_alive{false};
    std::atomic<uint64_t> mux_keepalive_rx_bytes{0};
    std::atomic<int> mux_keepalive_last_rc{0};
    std::thread mux_keepalive_thread;

    ActiveBackend active_backend = ActiveBackend::None;
    int claimed_interface = -1;
    int usbmux_config_value = 1;
    uint8_t bulk_in_ep = 0;
    uint8_t bulk_out_ep = 0;
    uint32_t read_timeout_ms = 100;
    uint32_t write_timeout_ms = 500;
    std::atomic<bool> device_disconnected{false};

    // Real-time kernel URB / Bulk I/O flight-recorder counters
    std::atomic<uint64_t> urb_reap_ok{0};
    std::atomic<uint64_t> urb_rx_bytes{0};
    std::atomic<uint64_t> urb_timeouts{0};
    std::atomic<uint64_t> urb_zlp{0};
    std::atomic<uint64_t> urb_errors{0};
    std::atomic<int> last_urb_rc{0};
    std::atomic<int> clear_halt_in_rc{0};
    std::atomic<int> clear_halt_out_rc{0};

    std::atomic<uint64_t> bulk_tx_ok{0};
    std::atomic<uint64_t> bulk_tx_bytes{0};
    std::atomic<uint64_t> bulk_tx_err{0};
    std::atomic<int> last_tx_rc{0};

    void ResetDiagCounters() {
        urb_reap_ok.store(0, std::memory_order_relaxed);
        urb_rx_bytes.store(0, std::memory_order_relaxed);
        urb_timeouts.store(0, std::memory_order_relaxed);
        urb_zlp.store(0, std::memory_order_relaxed);
        urb_errors.store(0, std::memory_order_relaxed);
        last_urb_rc.store(0, std::memory_order_relaxed);
        clear_halt_in_rc.store(0, std::memory_order_relaxed);
        clear_halt_out_rc.store(0, std::memory_order_relaxed);
        bulk_tx_ok.store(0, std::memory_order_relaxed);
        bulk_tx_bytes.store(0, std::memory_order_relaxed);
        bulk_tx_err.store(0, std::memory_order_relaxed);
        last_tx_rc.store(0, std::memory_order_relaxed);
        mux_keepalive_alive.store(false, std::memory_order_relaxed);
        mux_keepalive_rx_bytes.store(0, std::memory_order_relaxed);
        mux_keepalive_last_rc.store(0, std::memory_order_relaxed);
    }

    void StopMuxKeepalive() {
        mux_keepalive_stop.store(true, std::memory_order_release);
        if (mux_keepalive_thread.joinable()) {
            mux_keepalive_thread.join();
        }
        mux_keepalive_alive.store(false, std::memory_order_release);
        if (mux_handle0) {
            if (mux_claimed_interface >= 0) {
                api0.release_interface(mux_handle0, mux_claimed_interface);
            }
            api0.close(mux_handle0);
            mux_handle0 = nullptr;
        }
        if (mux_handle) {
            if (mux_claimed_interface >= 0) {
                api.release_interface(mux_handle, mux_claimed_interface);
            }
            api.close(mux_handle);
            mux_handle = nullptr;
        }
        mux_claimed_interface = -1;
    }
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

std::string UsbIosTransport::GetTransportDiagSummary() const {
#ifdef _WIN32
    const char* bname = (impl_->active_backend == Impl::ActiveBackend::LibUsb0)
                            ? "libusb0"
                            : ((impl_->active_backend == Impl::ActiveBackend::LibUsb1) ? "libusb-1.0" : "none");
    char buf[384] = {0};
    std::snprintf(
        buf,
        sizeof(buf),
        "backend=%s, ep=(in=0x%02X,out=0x%02X), clear_halt=(%d,%d), rx_ok=%llu (%lluB, zlp=%llu, timeout=%llu, err=%llu, last_rc=%d), tx_ok=%llu (%lluB, err=%llu, last_rc=%d), mux_keepalive=%s(rx=%lluB,rc=%d)",
        bname,
        impl_->bulk_in_ep,
        impl_->bulk_out_ep,
        impl_->clear_halt_in_rc.load(std::memory_order_relaxed),
        impl_->clear_halt_out_rc.load(std::memory_order_relaxed),
        static_cast<unsigned long long>(impl_->urb_reap_ok.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->urb_rx_bytes.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->urb_zlp.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->urb_timeouts.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->urb_errors.load(std::memory_order_relaxed)),
        impl_->last_urb_rc.load(std::memory_order_relaxed),
        static_cast<unsigned long long>(impl_->bulk_tx_ok.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->bulk_tx_bytes.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(impl_->bulk_tx_err.load(std::memory_order_relaxed)),
        impl_->last_tx_rc.load(std::memory_order_relaxed),
        impl_->mux_keepalive_alive.load(std::memory_order_relaxed) ? "alive" : "off",
        static_cast<unsigned long long>(impl_->mux_keepalive_rx_bytes.load(std::memory_order_relaxed)),
        impl_->mux_keepalive_last_rc.load(std::memory_order_relaxed));
    return buf;
#else
    return "backend=none";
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
            impl_->api0.set_altinterface = reinterpret_cast<decltype(impl_->api0.set_altinterface)>(
                GetProcAddress(dll0, "usb_set_altinterface"));
            impl_->api0.bulk_setup_async = reinterpret_cast<decltype(impl_->api0.bulk_setup_async)>(
                GetProcAddress(dll0, "usb_bulk_setup_async"));
            impl_->api0.submit_async = reinterpret_cast<decltype(impl_->api0.submit_async)>(
                GetProcAddress(dll0, "usb_submit_async"));
            impl_->api0.reap_async_nocancel = reinterpret_cast<decltype(impl_->api0.reap_async_nocancel)>(
                GetProcAddress(dll0, "usb_reap_async_nocancel"));
            impl_->api0.cancel_async = reinterpret_cast<decltype(impl_->api0.cancel_async)>(
                GetProcAddress(dll0, "usb_cancel_async"));
            impl_->api0.free_async = reinterpret_cast<decltype(impl_->api0.free_async)>(
                GetProcAddress(dll0, "usb_free_async"));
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
    impl_->ResetDiagCounters();

    auto emit_stage = [&](uint8_t st_num, StageTraceState st_state, std::string_view detail) {
        if (cfg.on_status_log) {
            cfg.on_status_log(FormatHostStageLine(st_num, st_state, detail));
        }
    };

    const bool apple_service_running = IsAppleMobileDeviceServiceRunning();
    bool completed_standalone_pair = false;
    bool verified_valeria_trust = false;
    int standalone_pair_failures = 0;
    int valeria_trust_failures = 0;
    bool sent_hidden_config_request = false;
    bool settled_after_reenum = false;
    bool observed_reenum_detach = false;
    int hidden_config_retries = 0;
    auto reenum_send_tp = std::chrono::steady_clock::now();
    uint8_t last_seen_live_configs = 0;
    uint16_t last_seen_pid = 0;
    int last_total_busses0 = 0;
    int last_non_apple_devs0 = 0;
    bool logged_s01_pass = false;
    bool logged_s02_pass = false;
    bool logged_libusb0_backend = false;
    bool logged_standalone_engine = false;

    for (int attempt = 0; attempt < 60; ++attempt) {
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
            last_total_busses0 = 0;
            last_non_apple_devs0 = 0;
            for (LibUsb0Bus* b = busses; b != nullptr; b = b->next) {
                ++last_total_busses0;
                for (LibUsb0Device* d = b->devices; d != nullptr; d = d->next) {
                    if (d->descriptor.idVendor != kAppleVendorId) {
                        ++last_non_apple_devs0;
                    }
                }
            }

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
                    last_seen_pid = desc.idProduct;

                    if (!logged_s01_pass) {
                        char s1[256] = {0};
                        std::snprintf(
                            s1,
                            sizeof(s1),
                            "Backend=libusb0, Slot=%s, VID=0x05AC, PID=0x%04X, bcdUSB=0x%04X, CachedCfgs=%u",
                            dev->filename,
                            desc.idProduct,
                            desc.bcdUSB,
                            desc.bNumConfigurations);
                        emit_stage(1, StageTraceState::Passed, s1);
                        logged_s01_pass = true;
                    }

                    SetLastError(0);
                    LibUsb0DevHandle* h = impl_->api0.open(dev);
                    DWORD open_win_err = GetLastError();
                    if (!h) {
                        if (!sent_hidden_config_request) {
                            std::string open_detail =
                                std::string("usb_open(") + dev->filename + ") failed: WinErr=" +
                                std::to_string(open_win_err) + ", libusb0=" + SafeLibUsb0Error(impl_->api0);
                            emit_stage(2, StageTraceState::Failed, open_detail);
                            if (out_error && out_error->empty()) {
                                *out_error = std::string("Found iPhone/iPad via libusb0 (VID 05AC), but usb_open failed (WinErr=") +
                                             std::to_string(open_win_err) + "): " +
                                             SafeLibUsb0Error(impl_->api0) +
                                             ". Re-plug USB once or run Repair Driver.";
                            }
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

                    uint8_t active_cfg_byte = 0;
                    int act_cfg_rc = impl_->api0.control_msg(
                        h, 0x80, 0x08, 0, 0, reinterpret_cast<char*>(&active_cfg_byte), 1, 500);
                    int live_active_cfg = (act_cfg_rc == 1) ? static_cast<int>(active_cfg_byte) : -1;

                    auto match = InspectLiveDeviceConfigs0(impl_->api0, h, dev);
                    last_seen_live_configs = match.live_num_configs;

                    if (!logged_s02_pass) {
                        std::string s2 = "Product=" + prod_str +
                                         ", SerialLen=" + std::to_string(serial_str.size()) +
                                         ", ActiveCfg=" + std::to_string(live_active_cfg) +
                                         ", LiveCfgs=" + std::to_string(match.live_num_configs) +
                                         ", CachedCfgs=" + std::to_string(desc.bNumConfigurations);
                        if (!match.layout_summary.empty()) {
                            s2 += " | " + match.layout_summary;
                        }
                        emit_stage(2, StageTraceState::Passed, s2);
                        logged_s02_pass = true;
                    }

                    if (!match.found_qt) {
                        if (apple_service_running && !sent_hidden_config_request) {
                            emit_stage(3, StageTraceState::Skipped, "Apple Mobile Device Service is running; yielding USBMux to Apple daemon.");
                            emit_stage(4, StageTraceState::Skipped, "Using Apple Mobile Device Service coexistence mode.");
                        } else if (!apple_service_running && !completed_standalone_pair && !match.found_usbmux) {
                            emit_stage(3, StageTraceState::Failed, "No USBMux (0xFF/0xFE/0x02) interface found in initial descriptors.");
                        } else if (!apple_service_running && !completed_standalone_pair && match.found_usbmux) {
                            if (!logged_standalone_engine && cfg.on_status_log) {
                                cfg.on_status_log(
                                    "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                                logged_standalone_engine = true;
                            }
                            {
                                char s3w[160] = {0};
                                std::snprintf(
                                    s3w,
                                    sizeof(s3w),
                                    "Claiming Cfg#%d If#%d (EP IN=0x%02X, OUT=0x%02X, MPS=%u)...",
                                    match.usbmux_config_value,
                                    match.usbmux_interface_number,
                                    match.usbmux_in_ep,
                                    match.usbmux_out_ep,
                                    match.usbmux_out_max_pkt);
                                emit_stage(3, StageTraceState::Waiting, s3w);
                            }
                            if (standalone_pair_failures > 0 && match.usbmux_config_value > 1) {
                                // iOS only answers 0xFEEDFACE mux VERSION once per USB configuration activation;
                                // cycle configuration 1 -> usbmux_config_value so retry gets a fresh mux state.
                                impl_->api0.set_configuration(h, 1);
                                SleepCancellableMs(120, stop_flag);
                            }
                            std::string pair_err;
                            std::string last_pair_log;
                            StandalonePairOutcome pair_res = RunEphemeralStandaloneUsbPairing0(
                                impl_->api0,
                                h,
                                match.usbmux_config_value,
                                match.usbmux_interface_number,
                                match.usbmux_in_ep,
                                match.usbmux_out_ep,
                                match.usbmux_out_max_pkt,
                                true,
                                nullptr,
                                serial_udid,
                                stop_flag,
                                [&](std::string_view pmsg) {
                                    last_pair_log.assign(pmsg);
                                    if (cfg.on_status_log) cfg.on_status_log(pmsg);
                                },
                                &pair_err);
                            if (pair_res == StandalonePairOutcome::Cancelled) {
                                impl_->api0.close(h);
                                if (out_error) *out_error = "Cancelled by stop request.";
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::UserDeniedTrust ||
                                pair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                                emit_stage(3, StageTraceState::Passed, "USBMux & lockdownd TCP:62078 connected.");
                                emit_stage(4, StageTraceState::Failed, pair_err);
                                impl_->api0.close(h);
                                if (out_error) *out_error = pair_err;
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::PairedAndVerified) {
                                char s3p[160] = {0};
                                std::snprintf(
                                    s3p,
                                    sizeof(s3p),
                                    "Cfg#%d If#%d USBMux & TCP:62078 handshake OK.",
                                    match.usbmux_config_value,
                                    match.usbmux_interface_number);
                                emit_stage(3, StageTraceState::Passed, s3p);
                                emit_stage(
                                    4,
                                    StageTraceState::Passed,
                                    last_pair_log.empty() ? "PairRecord + StartSession TLS 1.2 verified." : last_pair_log);
                                completed_standalone_pair = true;
                            } else if (pair_res == StandalonePairOutcome::SkippedAppleService) {
                                emit_stage(3, StageTraceState::Skipped, "USBMux already claimed by host service.");
                                emit_stage(4, StageTraceState::Skipped, "Yielded pairing to active host service.");
                                completed_standalone_pair = true;
                            } else {
                                // Never switch an untrusted device into QuickTime mode — retry cleanly or report E301!
                                ++standalone_pair_failures;
                                impl_->api0.close(h);
                                if (standalone_pair_failures >= 3) {
                                    std::string fail_d = pair_err.empty() ? std::string("protocol error") : pair_err;
                                    bool mux_stage_err = (fail_d.find("claim_interface") != std::string::npos ||
                                                          fail_d.find("set_configuration") != std::string::npos ||
                                                          fail_d.find("usbmux") != std::string::npos ||
                                                          fail_d.find("MUX_PROTO") != std::string::npos ||
                                                          fail_d.find("port 62078") != std::string::npos);
                                    if (mux_stage_err) {
                                        emit_stage(3, StageTraceState::Failed, fail_d);
                                    } else {
                                        emit_stage(3, StageTraceState::Passed, "USBMux connected.");
                                        emit_stage(4, StageTraceState::Failed, fail_d);
                                    }
                                    if (out_error) {
                                        *out_error = "Standalone iOS lockdownd pairing failed: " + fail_d;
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
                            // Close the pairing handle first and open a fresh pristine control handle so
                            // 0x40/0x52 is submitted without any prior interface/pipe state on the handle,
                            // and NEVER send a second request onto the disconnecting handle!
                            impl_->api0.close(h);
                            h = nullptr;
                            SleepCancellableMs(60, stop_flag);
                            SetLastError(0);
                            LibUsb0DevHandle* ctrl_h = impl_->api0.open(dev);
                            if (ctrl_h) {
                                SetLastError(0);
                                char dummy[4] = {0};
                                int ctrl_rc = impl_->api0.control_msg(ctrl_h, 0x40, 0x52, 0x0000, 0x0002, dummy, 0, 1000);
                                DWORD ctrl_win_err = GetLastError();
                                if (ctrl_rc == kLibUsb0ErrAccess || ctrl_rc == kLibUsb0ErrBusy) {
                                    std::string cfail =
                                        "0x40/0x52 failed: rc=" + std::to_string(ctrl_rc) +
                                        ", WinErr=" + std::to_string(ctrl_win_err) +
                                        " (" + SafeLibUsb0Error(impl_->api0) + ")";
                                    emit_stage(5, StageTraceState::Failed, cfail);
                                    if (out_error) {
                                        *out_error = "QuickTime hidden-config control_transfer failed (code " +
                                                     std::to_string(ctrl_rc) + ": " + SafeLibUsb0Error(impl_->api0) +
                                                     "). Verify libusb0 UpperFilter permissions and close conflicting USB tools.";
                                    }
                                    impl_->api0.close(ctrl_h);
                                    fatal_perm_error = true;
                                    break;
                                }
                                impl_->api0.close(ctrl_h);
                                std::string s5w =
                                    "Sent 0x40/0x52 (rc=" + std::to_string(ctrl_rc) +
                                    ", WinErr=" + std::to_string(ctrl_win_err) +
                                    ", prev_live_cfgs=" + std::to_string(match.live_num_configs) +
                                    "); waiting for Config #5 re-enumeration...";
                                emit_stage(5, StageTraceState::Waiting, s5w);
                                sent_hidden_config_request = true;
                                reenum_send_tp = std::chrono::steady_clock::now();
                            } else {
                                emit_stage(
                                    5,
                                    StageTraceState::Waiting,
                                    "Could not open control handle for 0x52 (WinErr=" + std::to_string(GetLastError()) +
                                        "); retrying...");
                            }
                        } else if (match.live_num_configs > 0) {
                            double wait_sec = std::chrono::duration<double>(
                                                  std::chrono::steady_clock::now() - reenum_send_tp)
                                                  .count();
                            if (wait_sec >= 4.0 && hidden_config_retries == 0) {
                                ++hidden_config_retries;
                                if (!apple_service_running && match.found_usbmux) {
                                    std::string dummy_err;
                                    RunEphemeralStandaloneUsbPairing0(
                                        impl_->api0,
                                        h,
                                        match.usbmux_config_value,
                                        match.usbmux_interface_number,
                                        match.usbmux_in_ep,
                                        match.usbmux_out_ep,
                                        match.usbmux_out_max_pkt,
                                        true,
                                        nullptr,
                                        serial_udid,
                                        stop_flag,
                                        StandalonePairLogFn{},
                                        &dummy_err);
                                }
                                impl_->api0.close(h);
                                h = nullptr;
                                SleepCancellableMs(60, stop_flag);
                                LibUsb0DevHandle* ctrl_h = impl_->api0.open(dev);
                                if (ctrl_h) {
                                    SetLastError(0);
                                    char dummy[4] = {0};
                                    int ctrl_rc =
                                        impl_->api0.control_msg(ctrl_h, 0x40, 0x52, 0x0000, 0x0002, dummy, 0, 1000);
                                    DWORD c_werr = GetLastError();
                                    impl_->api0.close(ctrl_h);
                                    emit_stage(
                                        5,
                                        StageTraceState::Waiting,
                                        "Device still has LiveCfgs=" + std::to_string(match.live_num_configs) +
                                            " after 4s; re-sent 0x40/0x52 (rc=" + std::to_string(ctrl_rc) +
                                            ", WinErr=" + std::to_string(c_werr) + ")...");
                                    reenum_send_tp = std::chrono::steady_clock::now();
                                }
                            } else if (wait_sec >= 3.5 && hidden_config_retries == 1) {
                                ++hidden_config_retries;
                                SetLastError(0);
                                char dummy[4] = {0};
                                int ctrl_rc = impl_->api0.control_msg(h, 0xC0, 0x52, 0x0000, 0x0002, dummy, 1, 1000);
                                DWORD c_werr = GetLastError();
                                emit_stage(
                                    5,
                                    StageTraceState::Waiting,
                                    "Trying vendor IN mode-switch 0xC0/0x52 (rc=" + std::to_string(ctrl_rc) +
                                        ", WinErr=" + std::to_string(c_werr) + ")...");
                                reenum_send_tp = std::chrono::steady_clock::now();
                            }
                        }
                        if (h) {
                            impl_->api0.close(h);
                        }
                        handled_by_libusb0 = true;
                        break;  // Wait briefly for USB descriptor re-enumeration before rescanning
                    }

                    if (!sent_hidden_config_request && !settled_after_reenum) {
                        settled_after_reenum = true;
                        if (!completed_standalone_pair) {
                            emit_stage(3, StageTraceState::Skipped, "Device arrived already in Valeria Config #" + std::to_string(match.qt_config_value) + ".");
                            emit_stage(4, StageTraceState::Skipped, "Trust verification will run on Config #" + std::to_string(match.qt_config_value) + " USBMux (Stage S07).");
                        }
                        emit_stage(
                            5,
                            StageTraceState::Skipped,
                            "QuickTime SubClass 0x2A already exposed (LiveCfgs=" +
                                std::to_string(match.live_num_configs) + " | " + match.layout_summary + ").");
                    } else if (sent_hidden_config_request && !settled_after_reenum) {
                        settled_after_reenum = true;
                        long long reenum_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                                  std::chrono::steady_clock::now() - reenum_send_tp)
                                                  .count();
                        std::string s5p =
                            "Config #" + std::to_string(match.qt_config_value) + " (SubClass 0x2A) detected in " +
                            std::to_string(reenum_ms) + "ms (LiveCfgs=" + std::to_string(match.live_num_configs) +
                            ", CachedCfgs=" + std::to_string(desc.bNumConfigurations) +
                            ", SawDetach=" + std::string(observed_reenum_detach ? "1" : "0") +
                            ") | " + match.layout_summary;
                        emit_stage(5, StageTraceState::Passed, s5p);
                        impl_->api0.close(h);
                        SleepCancellableMs(400, stop_flag);
                        handled_by_libusb0 = true;
                        break;
                    }

                    if (valeria_trust_failures > 0 && match.usbmux_config_value > 0 &&
                        match.usbmux_config_value != match.qt_config_value) {
                        // Force a fresh USB configuration transition so Config 5's usbmux answers 0xFEEDFACE again.
                        impl_->api0.set_configuration(h, match.usbmux_config_value);
                        SleepCancellableMs(150, stop_flag);
                    }

                    SetLastError(0);
                    int set_rc = impl_->api0.set_configuration(h, match.qt_config_value);
                    DWORD set_win_err = GetLastError();
                    if (set_rc < 0) {
                        std::string s6f =
                            "usb_set_configuration(" + std::to_string(match.qt_config_value) +
                            ") failed: rc=" + std::to_string(set_rc) + ", WinErr=" + std::to_string(set_win_err) +
                            " (" + SafeLibUsb0Error(impl_->api0) + ")";
                        emit_stage(6, StageTraceState::Failed, s6f);
                        if (out_error) {
                            *out_error = "libusb0 set_configuration(" + std::to_string(match.qt_config_value) +
                                         ") failed (code " + std::to_string(set_rc) + ", WinErr=" +
                                         std::to_string(set_win_err) + ": " +
                                         SafeLibUsb0Error(impl_->api0) +
                                         "). Check that libusb0 UpperFilter is installed on the composite parent.";
                        }
                        impl_->api0.close(h);
                        continue;
                    }
                    {
                        uint8_t verify_cfg = 0;
                        int vrc = impl_->api0.control_msg(
                            h, 0x80, 0x08, 0, 0, reinterpret_cast<char*>(&verify_cfg), 1, 500);
                        emit_stage(
                            6,
                            StageTraceState::Passed,
                            "usb_set_configuration(" + std::to_string(match.qt_config_value) +
                                ") rc=0, Verified ActiveCfg=" +
                                (vrc == 1 ? std::to_string(verify_cfg) : std::string("n/a")));
                    }

                    // After USB re-enumeration into Valeria Config #5, open a dedicated second handle for
                    // Config #5's coexisting usbmux interface, run StartSession (+ Schannel TLS 1.2) so iOS
                    // sets TrustedHostAttached = true on this USB attachment, AND keep that usbmux interface
                    // claimed & drained in the background (matching patched usbmuxd behavior!).
                    if (apple_service_running) {
                        emit_stage(7, StageTraceState::Skipped, "Apple Mobile Device Service manages Config #5 USBMux.");
                    } else if (!match.found_qt_usbmux) {
                        emit_stage(7, StageTraceState::Skipped, "No coexisting USBMux interface in QuickTime configuration.");
                    } else if (!verified_valeria_trust) {
                        if (!logged_standalone_engine && cfg.on_status_log) {
                            cfg.on_status_log(
                                "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                            logged_standalone_engine = true;
                        }
                        emit_stage(
                            7,
                            StageTraceState::Waiting,
                            "Opening secondary handle mux_h for Config #" + std::to_string(match.qt_config_value) +
                                " If#" + std::to_string(match.qt_usbmux_interface_number) + "...");
                        SetLastError(0);
                        LibUsb0DevHandle* mux_h = impl_->api0.open(dev);
                        DWORD mux_open_werr = GetLastError();
                        if (!mux_h) {
                            impl_->api0.close(h);
                            ++valeria_trust_failures;
                            if (valeria_trust_failures >= 5) {
                                std::string mfail = "Failed opening Valeria mux_h (WinErr=" + std::to_string(mux_open_werr) + ")";
                                emit_stage(7, StageTraceState::Failed, mfail);
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd failed to open Valeria usbmux handle (WinErr=" +
                                                 std::to_string(mux_open_werr) + ").";
                                }
                                fatal_perm_error = true;
                            } else {
                                handled_by_libusb0 = true;
                            }
                            break;
                        }

                        std::string vpair_err;
                        std::string vpair_log;
                        std::unique_ptr<LibUsb0AsyncBulkReader> keepalive_reader;
                        StandalonePairOutcome vpair_res = RunEphemeralStandaloneUsbPairing0(
                            impl_->api0,
                            mux_h,
                            match.qt_config_value,
                            match.qt_usbmux_interface_number,
                            match.qt_usbmux_in_ep,
                            match.qt_usbmux_out_ep,
                            match.qt_usbmux_out_max_pkt,
                            false,
                            &keepalive_reader,
                            serial_udid,
                            stop_flag,
                            [&](std::string_view pmsg) {
                                vpair_log.assign(pmsg);
                                if (!completed_standalone_pair && cfg.on_status_log) {
                                    cfg.on_status_log(pmsg);
                                }
                            },
                            &vpair_err);
                        if (vpair_res == StandalonePairOutcome::Cancelled) {
                            impl_->api0.close(mux_h);
                            impl_->api0.close(h);
                            if (out_error) *out_error = "Cancelled by stop request.";
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::UserDeniedTrust ||
                            vpair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                            emit_stage(7, StageTraceState::Failed, vpair_err);
                            impl_->api0.close(mux_h);
                            impl_->api0.close(h);
                            if (out_error) *out_error = vpair_err;
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::PairedAndVerified && keepalive_reader) {
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                            impl_->mux_handle0 = mux_h;
                            impl_->mux_claimed_interface = match.qt_usbmux_interface_number;
                            impl_->mux_keepalive_stop.store(false, std::memory_order_release);
                            impl_->mux_keepalive_alive.store(true, std::memory_order_release);
                            std::atomic<bool>* mux_stop_ptr = &impl_->mux_keepalive_stop;
                            std::atomic<bool>* mux_alive_ptr = &impl_->mux_keepalive_alive;
                            std::atomic<uint64_t>* mux_rx_ptr = &impl_->mux_keepalive_rx_bytes;
                            std::atomic<int>* mux_rc_ptr = &impl_->mux_keepalive_last_rc;
                            impl_->mux_keepalive_thread = std::thread(
                                [reader = std::move(keepalive_reader),
                                 mux_stop_ptr,
                                 mux_alive_ptr,
                                 mux_rx_ptr,
                                 mux_rc_ptr]() mutable {
                                    uint8_t drain_buf[4096];
                                    while (!mux_stop_ptr->load(std::memory_order_acquire)) {
                                        int r = reader->ReadSome(drain_buf, sizeof(drain_buf), 150);
                                        if (r > 0) {
                                            mux_rx_ptr->fetch_add(static_cast<uint64_t>(r), std::memory_order_relaxed);
                                        } else if (r < 0) {
                                            mux_rc_ptr->store(r, std::memory_order_relaxed);
                                            break;
                                        }
                                    }
                                    reader->Stop();
                                    mux_alive_ptr->store(false, std::memory_order_release);
                                });
                            std::string s7p =
                                "Config #" + std::to_string(match.qt_config_value) + " If#" +
                                std::to_string(match.qt_usbmux_interface_number) +
                                " StartSession+TLS1.2 OK, background keepalive active.";
                            if (!vpair_log.empty()) {
                                s7p += " (" + vpair_log + ")";
                            }
                            emit_stage(7, StageTraceState::Passed, s7p);
                        } else if (vpair_res == StandalonePairOutcome::SkippedAppleService) {
                            impl_->api0.close(mux_h);
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                            emit_stage(7, StageTraceState::Skipped, "Config #5 USBMux already owned by host service.");
                        } else {
                            impl_->api0.close(mux_h);
                            impl_->api0.close(h);
                            ++valeria_trust_failures;
                            if (valeria_trust_failures >= 5) {
                                std::string vfail = vpair_err.empty() ? std::string("protocol error") : vpair_err;
                                emit_stage(7, StageTraceState::Failed, "Attempt #5 failed: " + vfail);
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd session on Valeria Config #" +
                                                 std::to_string(match.qt_config_value) + " failed: " + vfail;
                                }
                                fatal_perm_error = true;
                                break;
                            }
                            emit_stage(
                                7,
                                StageTraceState::Waiting,
                                "Retry #" + std::to_string(valeria_trust_failures) + " on Config #" +
                                    std::to_string(match.qt_config_value) + " lockdownd (" +
                                    (vpair_err.empty() ? std::string("retrying") : vpair_err) + ")...");
                            handled_by_libusb0 = true;
                            break;
                        }
                    }

                    SetLastError(0);
                    int claim_rc = impl_->api0.claim_interface(h, match.qt_interface_number);
                    if (claim_rc == kLibUsb0ErrInval) {
                        if (impl_->api0.set_configuration(h, match.qt_config_value) >= 0) {
                            claim_rc = impl_->api0.claim_interface(h, match.qt_interface_number);
                        }
                    }
                    DWORD claim_werr = GetLastError();
                    if (claim_rc < 0) {
                        std::string s8f =
                            "claim_interface(" + std::to_string(match.qt_interface_number) +
                            ") failed: rc=" + std::to_string(claim_rc) + ", WinErr=" + std::to_string(claim_werr) +
                            " (" + SafeLibUsb0Error(impl_->api0) + ")";
                        emit_stage(8, StageTraceState::Failed, s8f);
                        if (out_error) {
                            *out_error = "libusb0 claim_interface(" + std::to_string(match.qt_interface_number) +
                                         ") failed (code " + std::to_string(claim_rc) + ", WinErr=" +
                                         std::to_string(claim_werr) + ": " +
                                         SafeLibUsb0Error(impl_->api0) + ").";
                        }
                        impl_->StopMuxKeepalive();
                        verified_valeria_trust = false;
                        impl_->api0.close(h);
                        continue;
                    }

                    int alt_rc = 0;
                    if (match.qt_alt_setting > 0 && impl_->api0.set_altinterface) {
                        alt_rc = impl_->api0.set_altinterface(h, match.qt_alt_setting);
                    }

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

                    {
                        char qmsg[240] = {0};
                        std::snprintf(
                            qmsg,
                            sizeof(qmsg),
                            "Claimed Valeria SubClass 0x2A If#%d Alt#%d (alt_rc=%d, Config #%d, EP IN=0x%02X, EP OUT=0x%02X, Async=%d).",
                            match.qt_interface_number,
                            match.qt_alt_setting,
                            alt_rc,
                            match.qt_config_value,
                            match.bulk_in_ep,
                            match.bulk_out_ep,
                            impl_->api0.HasAsync() ? 1 : 0);
                        emit_stage(8, StageTraceState::Passed, qmsg);
                    }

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
                    last_seen_pid = desc.idProduct;

                    if (!logged_s01_pass) {
                        char s1[192] = {0};
                        std::snprintf(
                            s1,
                            sizeof(s1),
                            "Backend=libusb-1.0, VID=0x05AC, PID=0x%04X, bcdUSB=0x%04X, CachedCfgs=%u",
                            desc.idProduct,
                            desc.bcdUSB,
                            desc.bNumConfigurations);
                        emit_stage(1, StageTraceState::Passed, s1);
                        logged_s01_pass = true;
                    }

                    int raw_spd = impl_->api.get_device_speed ? impl_->api.get_device_speed(dev) : 0;
                    UsbLinkSpeed dev_speed = ConvertRawLibUsbSpeed(raw_spd, desc.bcdUSB);

                    libusb_device_handle* h = nullptr;
                    int open_rc = impl_->api.open(dev, &h);
                    if (open_rc != 0 || !h) {
                        if (!sent_hidden_config_request) {
                            const char* sname = impl_->api.strerror ? impl_->api.strerror(open_rc) : "open error";
                            emit_stage(
                                2,
                                StageTraceState::Failed,
                                "libusb_open failed: rc=" + std::to_string(open_rc) + " (" + sname + ")");
                            if (out_error && out_error->empty()) {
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
                    last_seen_live_configs = desc.bNumConfigurations;
                    if (!logged_s02_pass) {
                        emit_stage(
                            2,
                            StageTraceState::Passed,
                            "Backend=libusb-1.0, Product=" + prod_str + ", Cfgs=" +
                                std::to_string(desc.bNumConfigurations));
                        logged_s02_pass = true;
                    }

                    if (!match.found_qt) {
                        if (apple_service_running && !sent_hidden_config_request) {
                            emit_stage(3, StageTraceState::Skipped, "Apple Mobile Device Service is running; yielding USBMux.");
                            emit_stage(4, StageTraceState::Skipped, "Using Apple Mobile Device Service coexistence mode.");
                        } else if (!apple_service_running && !completed_standalone_pair && match.found_usbmux) {
                            if (!logged_standalone_engine && cfg.on_status_log) {
                                cfg.on_status_log(
                                    "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                                logged_standalone_engine = true;
                            }
                            if (standalone_pair_failures > 0 && match.usbmux_config_value > 1) {
                                impl_->api.set_configuration(h, 1);
                                SleepCancellableMs(120, stop_flag);
                            }
                            std::string pair_err;
                            std::string last_pair_log;
                            StandalonePairOutcome pair_res = RunEphemeralStandaloneUsbPairing(
                                impl_->api,
                                h,
                                match.usbmux_config_value,
                                match.usbmux_interface_number,
                                match.usbmux_in_ep,
                                match.usbmux_out_ep,
                                match.usbmux_out_max_pkt,
                                true,
                                false,
                                serial_udid,
                                stop_flag,
                                [&](std::string_view pmsg) {
                                    last_pair_log.assign(pmsg);
                                    if (cfg.on_status_log) cfg.on_status_log(pmsg);
                                },
                                &pair_err);
                            if (pair_res == StandalonePairOutcome::Cancelled) {
                                impl_->api.close(h);
                                if (out_error) *out_error = "Cancelled by stop request.";
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::UserDeniedTrust ||
                                pair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                                emit_stage(3, StageTraceState::Passed, "USBMux & lockdownd TCP:62078 connected.");
                                emit_stage(4, StageTraceState::Failed, pair_err);
                                impl_->api.close(h);
                                if (out_error) *out_error = pair_err;
                                fatal_perm_error = true;
                                break;
                            }
                            if (pair_res == StandalonePairOutcome::PairedAndVerified) {
                                emit_stage(3, StageTraceState::Passed, "USBMux & TCP:62078 handshake OK.");
                                emit_stage(
                                    4,
                                    StageTraceState::Passed,
                                    last_pair_log.empty() ? "PairRecord + StartSession TLS 1.2 verified." : last_pair_log);
                                completed_standalone_pair = true;
                            } else if (pair_res == StandalonePairOutcome::SkippedAppleService) {
                                emit_stage(3, StageTraceState::Skipped, "USBMux already claimed by host service.");
                                emit_stage(4, StageTraceState::Skipped, "Yielded pairing to active host service.");
                                completed_standalone_pair = true;
                            } else {
                                ++standalone_pair_failures;
                                impl_->api.close(h);
                                if (standalone_pair_failures >= 3) {
                                    std::string fail_d = pair_err.empty() ? std::string("protocol error") : pair_err;
                                    emit_stage(4, StageTraceState::Failed, fail_d);
                                    if (out_error) {
                                        *out_error = "Standalone iOS lockdownd pairing failed: " + fail_d;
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
                                const char* sname =
                                    impl_->api.strerror ? impl_->api.strerror(ctrl_rc) : "control error";
                                emit_stage(
                                    5,
                                    StageTraceState::Failed,
                                    "0x40/0x52 failed: rc=" + std::to_string(ctrl_rc) + " (" + sname + ")");
                                if (out_error) {
                                    *out_error = "QuickTime hidden-config control_transfer failed (code " +
                                                 std::to_string(ctrl_rc) + ": " + sname +
                                                 "). Verify libusb0 UpperFilter permissions and close conflicting USB tools.";
                                }
                                impl_->api.close(h);
                                fatal_perm_error = true;
                                break;
                            }
                            if (ctrl_rc < 0) {
                                impl_->api.control_transfer(h, 0xC0, 0x52, 0x0000, 0x0002, dummy, 1, 1000);
                            }
                            emit_stage(
                                5,
                                StageTraceState::Waiting,
                                "Sent 0x40/0x52 via libusb-1.0 (rc=" + std::to_string(ctrl_rc) +
                                    "); waiting for Config #5 re-enumeration...");
                            sent_hidden_config_request = true;
                            reenum_send_tp = std::chrono::steady_clock::now();
                        }
                        impl_->api.close(h);
                        break;
                    }

                    if (!settled_after_reenum) {
                        settled_after_reenum = true;
                        emit_stage(
                            5,
                            sent_hidden_config_request ? StageTraceState::Passed : StageTraceState::Skipped,
                            "Config #" + std::to_string(match.qt_config_value) + " (SubClass 0x2A) ready.");
                    }

                    if (valeria_trust_failures > 0 && match.usbmux_config_value > 0 &&
                        match.usbmux_config_value != match.qt_config_value) {
                        impl_->api.set_configuration(h, match.usbmux_config_value);
                        SleepCancellableMs(150, stop_flag);
                    }

                    int current_cfg = -1;
                    if (impl_->api.get_configuration(h, &current_cfg) != 0 || current_cfg != match.qt_config_value) {
                        int set_rc = impl_->api.set_configuration(h, match.qt_config_value);
                        if (set_rc != 0) {
                            const char* sname =
                                impl_->api.strerror ? impl_->api.strerror(set_rc) : "set_configuration error";
                            emit_stage(
                                6,
                                StageTraceState::Failed,
                                "libusb_set_configuration(" + std::to_string(match.qt_config_value) +
                                    ") failed: rc=" + std::to_string(set_rc) + " (" + sname + ")");
                            if (out_error) {
                                *out_error = "libusb_set_configuration(" + std::to_string(match.qt_config_value) +
                                             ") failed (code " + std::to_string(set_rc) + ": " + sname +
                                             "). Check that libusb0 UpperFilter is installed on the composite parent.";
                            }
                            impl_->api.close(h);
                            continue;
                        }
                    }
                    emit_stage(
                        6,
                        StageTraceState::Passed,
                        "libusb_set_configuration(" + std::to_string(match.qt_config_value) + ") OK.");

                    if (apple_service_running) {
                        emit_stage(7, StageTraceState::Skipped, "Apple Mobile Device Service manages Config #5 USBMux.");
                    } else if (!match.found_qt_usbmux) {
                        emit_stage(7, StageTraceState::Skipped, "No coexisting USBMux interface in QuickTime configuration.");
                    } else if (!verified_valeria_trust) {
                        if (!logged_standalone_engine && cfg.on_status_log) {
                            cfg.on_status_log(
                                "[Pair] Apple Mobile Device Service not detected — activating built-in iTunes-free trust engine...");
                            logged_standalone_engine = true;
                        }
                        libusb_device_handle* mux_h = nullptr;
                        if (impl_->api.open(dev, &mux_h) != 0 || !mux_h) {
                            impl_->api.close(h);
                            ++valeria_trust_failures;
                            if (valeria_trust_failures >= 5) {
                                emit_stage(7, StageTraceState::Failed, "Failed opening Valeria mux_h (libusb-1.0).");
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd failed to open Valeria usbmux handle.";
                                }
                                fatal_perm_error = true;
                            }
                            break;
                        }

                        std::string vpair_err;
                        StandalonePairOutcome vpair_res = RunEphemeralStandaloneUsbPairing(
                            impl_->api,
                            mux_h,
                            match.qt_config_value,
                            match.qt_usbmux_interface_number,
                            match.qt_usbmux_in_ep,
                            match.qt_usbmux_out_ep,
                            match.qt_usbmux_out_max_pkt,
                            false,
                            true,
                            serial_udid,
                            stop_flag,
                            completed_standalone_pair ? StandalonePairLogFn{} : cfg.on_status_log,
                            &vpair_err);
                        if (vpair_res == StandalonePairOutcome::Cancelled) {
                            impl_->api.close(mux_h);
                            impl_->api.close(h);
                            if (out_error) *out_error = "Cancelled by stop request.";
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::UserDeniedTrust ||
                            vpair_res == StandalonePairOutcome::DeviceLockedOrTimeout) {
                            emit_stage(7, StageTraceState::Failed, vpair_err);
                            impl_->api.close(mux_h);
                            impl_->api.close(h);
                            if (out_error) *out_error = vpair_err;
                            fatal_perm_error = true;
                            break;
                        }
                        if (vpair_res == StandalonePairOutcome::PairedAndVerified) {
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                            impl_->mux_handle = mux_h;
                            impl_->mux_claimed_interface = match.qt_usbmux_interface_number;
                            impl_->mux_keepalive_stop.store(false, std::memory_order_release);
                            impl_->mux_keepalive_alive.store(true, std::memory_order_release);
                            LibUsbApi* api_ptr = &impl_->api;
                            uint8_t mux_in_ep = match.qt_usbmux_in_ep;
                            std::atomic<bool>* mux_stop_ptr = &impl_->mux_keepalive_stop;
                            std::atomic<bool>* mux_alive_ptr = &impl_->mux_keepalive_alive;
                            std::atomic<uint64_t>* mux_rx_ptr = &impl_->mux_keepalive_rx_bytes;
                            std::atomic<int>* mux_rc_ptr = &impl_->mux_keepalive_last_rc;
                            impl_->mux_keepalive_thread = std::thread(
                                [api_ptr, mux_h, mux_in_ep, mux_stop_ptr, mux_alive_ptr, mux_rx_ptr, mux_rc_ptr]() {
                                    unsigned char drain_buf[4096];
                                    while (!mux_stop_ptr->load(std::memory_order_acquire)) {
                                        int xfer = 0;
                                        int r = api_ptr->bulk_transfer(
                                            mux_h, mux_in_ep, drain_buf, sizeof(drain_buf), &xfer, 150);
                                        if (xfer > 0) {
                                            mux_rx_ptr->fetch_add(static_cast<uint64_t>(xfer), std::memory_order_relaxed);
                                        }
                                        if (r != 0 && r != kLibUsbErrTimeout) {
                                            mux_rc_ptr->store(r, std::memory_order_relaxed);
                                            break;
                                        }
                                    }
                                    mux_alive_ptr->store(false, std::memory_order_release);
                                });
                            emit_stage(
                                7,
                                StageTraceState::Passed,
                                "Config #" + std::to_string(match.qt_config_value) +
                                    " StartSession+TLS1.2 OK, background keepalive active.");
                        } else if (vpair_res == StandalonePairOutcome::SkippedAppleService) {
                            impl_->api.close(mux_h);
                            verified_valeria_trust = true;
                            completed_standalone_pair = true;
                            emit_stage(7, StageTraceState::Skipped, "Config #5 USBMux already owned by host service.");
                        } else {
                            impl_->api.close(mux_h);
                            impl_->api.close(h);
                            ++valeria_trust_failures;
                            if (valeria_trust_failures >= 5) {
                                std::string vfail = vpair_err.empty() ? std::string("protocol error") : vpair_err;
                                emit_stage(7, StageTraceState::Failed, "Attempt #5 failed: " + vfail);
                                if (out_error) {
                                    *out_error = "Standalone iOS lockdownd session on Valeria Config #" +
                                                 std::to_string(match.qt_config_value) + " failed: " + vfail;
                                }
                                fatal_perm_error = true;
                                break;
                            }
                            emit_stage(
                                7,
                                StageTraceState::Waiting,
                                "Retry #" + std::to_string(valeria_trust_failures) + " on Config #" +
                                    std::to_string(match.qt_config_value) + " lockdownd...");
                            break;
                        }
                    }

                    int claim_rc = impl_->api.claim_interface(h, match.qt_interface_number);
                    if (claim_rc != 0) {
                        const char* sname = impl_->api.strerror ? impl_->api.strerror(claim_rc) : "claim error";
                        emit_stage(
                            8,
                            StageTraceState::Failed,
                            "libusb_claim_interface(" + std::to_string(match.qt_interface_number) +
                                ") failed: rc=" + std::to_string(claim_rc) + " (" + sname + ")");
                        if (out_error) {
                            *out_error = "libusb_claim_interface(" + std::to_string(match.qt_interface_number) +
                                         ") failed (code " + std::to_string(claim_rc) + ": " + sname + ").";
                        }
                        impl_->StopMuxKeepalive();
                        verified_valeria_trust = false;
                        impl_->api.close(h);
                        continue;
                    }

                    impl_->handle = h;
                    impl_->active_backend = Impl::ActiveBackend::LibUsb1;
                    impl_->claimed_interface = match.qt_interface_number;
                    impl_->usbmux_config_value = match.usbmux_config_value;
                    impl_->bulk_in_ep = match.bulk_in_ep;
                    impl_->bulk_out_ep = match.bulk_out_ep;
                    impl_->device_disconnected.store(false, std::memory_order_release);
                    connected_speed_ = dev_speed;

                    {
                        char qmsg[220] = {0};
                        std::snprintf(
                            qmsg,
                            sizeof(qmsg),
                            "Claimed Valeria SubClass 0x2A If#%d (Config #%d, EP IN=0x%02X, EP OUT=0x%02X, Backend=libusb-1.0).",
                            match.qt_interface_number,
                            match.qt_config_value,
                            match.bulk_in_ep,
                            match.bulk_out_ep);
                        emit_stage(8, StageTraceState::Passed, qmsg);
                    }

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

        if (!found_any_ios) {
            if (sent_hidden_config_request) {
                observed_reenum_detach = true;
            } else {
                emit_stage(
                    1,
                    StageTraceState::Failed,
                    "No Apple VID 0x05AC device exposed on libusb0 (busses=" +
                        std::to_string(last_total_busses0) + ", other_usb_devs=" +
                        std::to_string(last_non_apple_devs0) + ") or libusb-1.0.");
                if (out_error) {
                    *out_error = "No iOS USB device (VID 0x05AC) detected. Connect iPhone/iPad via USB and unlock.";
                }
                return false;
            }
        }

        if (!SleepCancellableMs(200, stop_flag)) {
            return false;
        }
    }

    std::string timeout_err;
    if (out_error && !out_error->empty()) {
        timeout_err = *out_error;
    } else if (completed_standalone_pair) {
        char ebuf[256] = {0};
        std::snprintf(
            ebuf,
            sizeof(ebuf),
            "QuickTime set_configuration / Valeria re-enumeration timed out (PID=0x%04X, live configs=%u, saw_detach=%d). Unlock the screen or re-plug USB.",
            last_seen_pid,
            static_cast<unsigned>(last_seen_live_configs),
            observed_reenum_detach ? 1 : 0);
        timeout_err = ebuf;
    } else {
        timeout_err = "Timed out waiting for iOS QuickTime SubClass 0x2A interface after re-enumeration.";
    }
    emit_stage(5, StageTraceState::Failed, timeout_err);
    if (out_error) {
        *out_error = timeout_err;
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
                impl_->bulk_tx_err.fetch_add(1, std::memory_order_relaxed);
                impl_->last_tx_rc.store(rc, std::memory_order_relaxed);
                if (rc == kLibUsb0ErrNoDev || rc == kLibUsb0ErrIo || rc == kLibUsb0ErrPipe) {
                    impl_->device_disconnected.store(true, std::memory_order_release);
                }
                return false;
            }
            impl_->bulk_tx_ok.fetch_add(1, std::memory_order_relaxed);
            impl_->bulk_tx_bytes.fetch_add(static_cast<uint64_t>(rc), std::memory_order_relaxed);
            impl_->last_tx_rc.store(rc, std::memory_order_relaxed);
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
            impl_->bulk_tx_err.fetch_add(1, std::memory_order_relaxed);
            impl_->last_tx_rc.store(rc != 0 ? rc : -1, std::memory_order_relaxed);
            if (rc == kLibUsbErrNoDevice || rc == kLibUsbErrIo || rc == kLibUsbErrPipe) {
                impl_->device_disconnected.store(true, std::memory_order_release);
            }
            return false;
        }
        impl_->bulk_tx_ok.fetch_add(1, std::memory_order_relaxed);
        impl_->bulk_tx_bytes.fetch_add(static_cast<uint64_t>(transferred), std::memory_order_relaxed);
        impl_->last_tx_rc.store(transferred, std::memory_order_relaxed);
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

        // Send standard USB CLEAR_FEATURE(ENDPOINT_HALT) (0x02, 0x01, 0, ep) over the wire right before
        // queuing Bulk IN URBs so iOS Valeria wakes up with DATA0 aligned on both host and device!
        {
            int c_in = 0, c_out = 0;
            ClearEndpointHaltWire0(
                impl_->api0, impl_->handle0, impl_->bulk_in_ep, impl_->bulk_out_ep, &c_in, &c_out);
            impl_->clear_halt_in_rc.store(c_in, std::memory_order_relaxed);
            impl_->clear_halt_out_rc.store(c_out, std::memory_order_relaxed);
        }

        constexpr int kLibUsb0ReadBufSize = 64 * 1024;
        if (impl_->api0.HasAsync()) {
            constexpr size_t kNumAsyncUrbs = 4;
            struct AsyncUrbSlot {
                void* ctx = nullptr;
                std::vector<char> buf;
                bool armed = false;
            };
            AsyncUrbSlot slots[kNumAsyncUrbs];
            for (size_t i = 0; i < kNumAsyncUrbs; ++i) {
                slots[i].buf.resize(kLibUsb0ReadBufSize, 0);
            }

            auto cancel_all_slots = [&]() {
                bool any_armed = false;
                for (size_t i = 0; i < kNumAsyncUrbs; ++i) {
                    if (slots[i].ctx && slots[i].armed) {
                        any_armed = true;
                        break;
                    }
                }
                if (any_armed) {
                    for (size_t i = 0; i < kNumAsyncUrbs; ++i) {
                        if (slots[i].ctx && slots[i].armed) {
                            impl_->api0.cancel_async(slots[i].ctx);
                            break;  // cancel_async aborts all pending URBs on the same endpoint
                        }
                    }
                    for (size_t i = 0; i < kNumAsyncUrbs; ++i) {
                        if (slots[i].ctx && slots[i].armed) {
                            impl_->api0.reap_async_nocancel(slots[i].ctx, 20);
                            slots[i].armed = false;
                        }
                    }
                }
            };

            struct ScopedUrbRingCleanup {
                LibUsb0Api& api0;
                AsyncUrbSlot* slots;
                size_t count;
                std::function<void()> cancel_fn;
                ~ScopedUrbRingCleanup() {
                    if (cancel_fn) cancel_fn();
                    for (size_t i = 0; i < count; ++i) {
                        if (slots[i].ctx) {
                            api0.free_async(&slots[i].ctx);
                            slots[i].ctx = nullptr;
                        }
                    }
                }
            } ring_guard{impl_->api0, slots, kNumAsyncUrbs, cancel_all_slots};

            auto arm_all_slots = [&]() -> int {
                for (size_t i = 0; i < kNumAsyncUrbs; ++i) {
                    if (!slots[i].ctx) {
                        int setup_rc = impl_->api0.bulk_setup_async(
                            impl_->handle0, &slots[i].ctx, impl_->bulk_in_ep);
                        if (setup_rc < 0 || !slots[i].ctx) {
                            slots[i].ctx = nullptr;
                            return (setup_rc < 0) ? setup_rc : kLibUsb0ErrIo;
                        }
                    }
                    if (!slots[i].armed) {
                        int sub_rc = impl_->api0.submit_async(
                            slots[i].ctx, slots[i].buf.data(), kLibUsb0ReadBufSize);
                        if (sub_rc < 0) {
                            return sub_rc;
                        }
                        slots[i].armed = true;
                    }
                }
                return 0;
            };

            int init_rc = arm_all_slots();
            if (init_rc < 0) {
                impl_->urb_errors.fetch_add(1, std::memory_order_relaxed);
                impl_->last_urb_rc.store(init_rc, std::memory_order_relaxed);
                impl_->device_disconnected.store(true, std::memory_order_release);
                if (out_error) {
                    *out_error = std::string("Failed submitting async Bulk IN URBs (libusb0): ") +
                                 SafeLibUsb0Error(impl_->api0) + " (" + std::to_string(init_rc) + ")";
                }
                return false;
            }

            size_t head = 0;
            int consecutive_pipe_stalls = 0;
            bool got_any_usb_bytes = false;
            bool retried_wakeup = false;
            const auto loop_start_tp = std::chrono::steady_clock::now();

            while (!stop_flag.load(std::memory_order_relaxed)) {
                int rc = impl_->api0.reap_async_nocancel(
                    slots[head].ctx, static_cast<int>(impl_->read_timeout_ms));

                if (rc > 0) {
                    slots[head].armed = false;
                    got_any_usb_bytes = true;
                    consecutive_pipe_stalls = 0;
                    impl_->urb_reap_ok.fetch_add(1, std::memory_order_relaxed);
                    impl_->urb_rx_bytes.fetch_add(static_cast<uint64_t>(rc), std::memory_order_relaxed);
                    impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
                    if (on_data &&
                        !on_data(std::span<const uint8_t>(
                            reinterpret_cast<const uint8_t*>(slots[head].buf.data()),
                            static_cast<size_t>(rc)))) {
                        return false;
                    }
                    if (!stop_flag.load(std::memory_order_relaxed)) {
                        int sub_rc = impl_->api0.submit_async(
                            slots[head].ctx, slots[head].buf.data(), kLibUsb0ReadBufSize);
                        if (sub_rc < 0) {
                            impl_->urb_errors.fetch_add(1, std::memory_order_relaxed);
                            impl_->last_urb_rc.store(sub_rc, std::memory_order_relaxed);
                            impl_->device_disconnected.store(true, std::memory_order_release);
                            if (out_error) {
                                *out_error = std::string("Async Bulk IN re-submit failed (libusb0): ") +
                                             SafeLibUsb0Error(impl_->api0) + " (" + std::to_string(sub_rc) + ")";
                            }
                            return false;
                        }
                        slots[head].armed = true;
                        head = (head + 1U) % kNumAsyncUrbs;
                    }
                    continue;
                }

                if (rc == 0) {
                    slots[head].armed = false;
                    impl_->urb_zlp.fetch_add(1, std::memory_order_relaxed);
                    impl_->last_urb_rc.store(0, std::memory_order_relaxed);
                    int sub_rc = impl_->api0.submit_async(
                        slots[head].ctx, slots[head].buf.data(), kLibUsb0ReadBufSize);
                    if (sub_rc >= 0) {
                        slots[head].armed = true;
                        head = (head + 1U) % kNumAsyncUrbs;
                        continue;
                    }
                    rc = sub_rc;
                }

                if (IsLibUsb0Timeout(rc)) {
                    impl_->urb_timeouts.fetch_add(1, std::memory_order_relaxed);
                    impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
                    // All 4 URBs stay armed in xHCI with zero ABORT_ENDPOINT / RESET_ENDPOINT!
                    if (!got_any_usb_bytes && !retried_wakeup) {
                        double idle_sec = std::chrono::duration<double>(
                                              std::chrono::steady_clock::now() - loop_start_tp)
                                              .count();
                        if (idle_sec >= 2.5) {
                            retried_wakeup = true;
                            cancel_all_slots();
                            int c_in = 0, c_out = 0;
                            ClearEndpointHaltWire0(
                                impl_->api0, impl_->handle0, impl_->bulk_in_ep, impl_->bulk_out_ep, &c_in, &c_out);
                            impl_->clear_halt_in_rc.store(c_in, std::memory_order_relaxed);
                            impl_->clear_halt_out_rc.store(c_out, std::memory_order_relaxed);
                            head = 0;
                            if (arm_all_slots() < 0) {
                                break;
                            }
                        }
                    }
                    continue;
                }

                slots[head].armed = false;
                impl_->urb_errors.fetch_add(1, std::memory_order_relaxed);
                impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
                if ((rc == kLibUsb0ErrPipe || rc == kLibUsb0ErrIo) && consecutive_pipe_stalls < 2 &&
                    !stop_flag.load(std::memory_order_relaxed)) {
                    ++consecutive_pipe_stalls;
                    cancel_all_slots();
                    int c_in = 0, c_out = 0;
                    ClearEndpointHaltWire0(
                        impl_->api0, impl_->handle0, impl_->bulk_in_ep, impl_->bulk_out_ep, &c_in, &c_out);
                    impl_->clear_halt_in_rc.store(c_in, std::memory_order_relaxed);
                    impl_->clear_halt_out_rc.store(c_out, std::memory_order_relaxed);
                    head = 0;
                    if (arm_all_slots() >= 0) {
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
                impl_->urb_reap_ok.fetch_add(1, std::memory_order_relaxed);
                impl_->urb_rx_bytes.fetch_add(static_cast<uint64_t>(rc), std::memory_order_relaxed);
                impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
                if (on_data && !on_data(std::span<const uint8_t>(buf.data(), static_cast<size_t>(rc)))) {
                    return false;
                }
                continue;
            }
            if (rc == 0) {
                impl_->urb_zlp.fetch_add(1, std::memory_order_relaxed);
                impl_->last_urb_rc.store(0, std::memory_order_relaxed);
                continue;
            }
            if (IsLibUsb0Timeout(rc)) {
                impl_->urb_timeouts.fetch_add(1, std::memory_order_relaxed);
                impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
                continue;
            }
            impl_->urb_errors.fetch_add(1, std::memory_order_relaxed);
            impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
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
    ClearEndpointHaltWire1(impl_->api, impl_->handle, impl_->bulk_in_ep, impl_->bulk_out_ep);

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

        if (transferred > 0) {
            consecutive_pipe_stalls = 0;
            impl_->urb_reap_ok.fetch_add(1, std::memory_order_relaxed);
            impl_->urb_rx_bytes.fetch_add(static_cast<uint64_t>(transferred), std::memory_order_relaxed);
            impl_->last_urb_rc.store(transferred, std::memory_order_relaxed);
            if (on_data && !on_data(std::span<const uint8_t>(buf.data(), static_cast<size_t>(transferred)))) {
                return false;
            }
        }
        if (rc == 0 || rc == kLibUsbErrTimeout) {
            if (rc == 0) {
                consecutive_pipe_stalls = 0;
                if (transferred == 0) {
                    impl_->urb_zlp.fetch_add(1, std::memory_order_relaxed);
                }
            } else {
                impl_->urb_timeouts.fetch_add(1, std::memory_order_relaxed);
                impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
            }
            continue;
        }
        impl_->urb_errors.fetch_add(1, std::memory_order_relaxed);
        impl_->last_urb_rc.store(rc, std::memory_order_relaxed);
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
    // Release any coexisting Config 5 usbmux keepalive handle FIRST so no interface remains claimed
    // when restoring the standard USBMux configuration below.
    impl_->StopMuxKeepalive();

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

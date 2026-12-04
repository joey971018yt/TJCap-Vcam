#pragma once

#include "ios_vcam/ios_lockdown_plist.h"
#include "ios_vcam/ios_pair_crypto.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ios_vcam {

// Abstract raw USB Bulk I/O callbacks for the usbmux interface (Class 0xFF, SubClass 0xFE, Protocol 0x02).
// Keeping this transport-agnostic allows 100% deterministic unit testing of the usbmux v1/v2 + TCP
// state machine on Linux & Windows without requiring physical hardware!
struct UsbmuxRawIoCallbacks {
    std::function<bool(std::span<const uint8_t> pkt)> bulk_write;
    // Returns > 0 on bytes read, 0 on read timeout (no error), or < 0 on fatal USB error.
    std::function<int(uint8_t* buf, size_t max_len, uint32_t timeout_ms)> bulk_read;
};

// Lightweight single-session usbmux (v1 & v2) + pseudo-TCP client for Apple lockdownd (TCP port 62078).
class UsbmuxLockdownClient {
public:
    static constexpr uint16_t kLockdowndPort = 62078;

    explicit UsbmuxLockdownClient(UsbmuxRawIoCallbacks io);
    ~UsbmuxLockdownClient();

    // Negotiates MUX_PROTO_VERSION (v1 or v2 + MUX_PROTO_SETUP) over the claimed USB Bulk interface.
    bool InitializeMuxVersion(
        const std::atomic<bool>* stop_flag = nullptr,
        std::string* out_error = nullptr);

    // Opens a pseudo-TCP stream to target port (default 62078 = lockdownd).
    bool OpenTcpConnection(
        uint16_t dst_port = kLockdowndPort,
        const std::atomic<bool>* stop_flag = nullptr,
        std::string* out_error = nullptr);

    // Sends raw stream bytes over an open pseudo-TCP connection using TH_ACK (0x10) only.
    bool SendRawTcpBytes(
        std::span<const uint8_t> data,
        std::string* out_error = nullptr);

    // Pumps incoming USB Bulk IN frames into the mux & pseudo-TCP stream buffer.
    bool PumpTcpStream(uint32_t timeout_ms, std::string* out_error = nullptr);

    std::vector<uint8_t>& MutableTcpRxStream() { return tcp_rx_stream_; }
    const std::vector<uint8_t>& TcpRxStream() const { return tcp_rx_stream_; }

    // Sends a 4-byte BE framed XML plist and waits for the matching plist response.
    bool ExchangePlist(
        const LockdownPlistDict& request,
        LockdownPlistDict& out_response,
        uint32_t timeout_ms = 5000,
        const std::atomic<bool>* stop_flag = nullptr,
        std::string* out_error = nullptr);

    // Cleanly sends TCP RST (0x04) teardown if a connection is open (never blocks on dead pipes).
    void CloseTcpConnection();

    uint32_t NegotiatedMuxVersion() const { return mux_version_; }
    bool IsTcpConnected() const { return tcp_connected_; }

private:
    bool SendMuxPacket(
        uint32_t proto,
        std::span<const uint8_t> sub_header,
        std::span<const uint8_t> payload);

    bool SendTcpSegment(uint8_t tcp_flags, std::span<const uint8_t> payload);

    // Pumps incoming USB data and dispatches all complete mux packets in stream order.
    bool PumpIncomingOnce(uint32_t timeout_ms, std::string* out_error);
    bool ProcessOneMuxPacket(uint32_t proto, std::span<const uint8_t> pkt, std::string* out_error);

    UsbmuxRawIoCallbacks io_;
    uint32_t mux_version_ = 0;  // 0 = uninitialized, 1 = v1 (8B hdr), 2 = v2 (16B 0xFEEDFACE hdr)
    bool mux_active_ = false;
    uint16_t mux_tx_seq_ = 0;
    uint16_t mux_rx_seq_ = 0xFFFFU;

    bool tcp_connected_ = false;
    bool tcp_refused_ = false;
    uint16_t next_sport_ = 49152;
    uint16_t sport_ = 0;
    uint16_t dport_ = 0;
    uint32_t tcp_tx_seq_ = 0;
    uint32_t tcp_rx_ack_ = 0;
    uint32_t tcp_tx_win_ = 131072;
    uint32_t tcp_peer_win_ = 131072;

    std::vector<uint8_t> mux_reassembly_buf_;
    std::vector<uint8_t> tcp_rx_stream_;
};

enum class StandalonePairOutcome : uint8_t {
    PairedAndVerified = 0,     // Existing or newly minted PairRecord verified via StartSession (+ TLS)
    SkippedAppleService = 1,   // Apple Mobile Device Service / Apple Devices daemon is running; yielded cleanly
    UserDeniedTrust = 2,       // User tapped "Don't Trust" on iPhone/iPad
    DeviceLockedOrTimeout = 3, // Screen locked or user did not tap "Trust" within timeout
    Cancelled = 4,             // Cancelled via stop_flag
    UsbOrProtocolError = 5,    // Interface busy / USB I/O error
};

using StandalonePairLogFn = std::function<void(std::string_view message)>;

using LockdownTlsHandshakeFn = std::function<bool(
    UsbmuxLockdownClient& mux_client,
    const IosPairRecord& record,
    std::string_view session_id,
    const std::atomic<bool>* stop_flag,
    std::string* out_error)>;

// Upgrades an open lockdownd TCP connection (after StartSession EnableSessionSSL=true) to TLS 1.2
// using Windows native Schannel + CNG ephemeral client certificate (HostCertificate + HostPrivateKey),
// sends an encrypted StopSession request, and cleanly shuts down TLS so iOS sets TrustedHostAttached=true!
bool PerformLockdownSessionTlsHandshake(
    UsbmuxLockdownClient& mux_client,
    const IosPairRecord& record,
    std::string_view session_id,
    const std::atomic<bool>* stop_flag = nullptr,
    std::string* out_error = nullptr);

// Checks whether Apple's user-mode Mobile Device pairing daemon ("Apple Mobile Device Service" or
// Microsoft Store's "AppleMobileDeviceProcess.exe") is currently running.
// Note: Does NOT falsely match kernel USB drivers like usbaapl64.sys!
bool IsAppleMobileDeviceServiceRunning();

// Runs the complete lockdownd trust check & interactive "Trust This Computer?" pairing flow over an already
// initialized UsbmuxLockdownClient (unit-testable on all platforms).
StandalonePairOutcome RunLockdownTrustHandshake(
    UsbmuxLockdownClient& mux_client,
    std::string_view udid,
    const std::atomic<bool>* stop_flag,
    const StandalonePairLogFn& on_log,
    std::string* out_error = nullptr,
    const std::function<bool(
        std::span<const uint8_t> dev_pub_pem,
        std::string_view buid,
        std::string_view hid,
        IosPairRecord& out_rec,
        std::string* err)>& custom_cert_gen = nullptr,
    const LockdownTlsHandshakeFn& custom_tls_handshake = nullptr);

}  // namespace ios_vcam

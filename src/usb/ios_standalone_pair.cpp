#include "ios_vcam/ios_standalone_pair.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace ios_vcam {

namespace {

constexpr uint32_t kMuxProtoVersion = 0U;
constexpr uint32_t kMuxProtoControl = 1U;
constexpr uint32_t kMuxProtoSetup = 2U;
constexpr uint32_t kMuxProtoTcp = 6U;  // IPPROTO_TCP
constexpr uint32_t kMuxV2Magic = 0xFEEDFACEU;

constexpr uint8_t kTcpFin = 0x01U;
constexpr uint8_t kTcpSyn = 0x02U;
constexpr uint8_t kTcpRst = 0x04U;
constexpr uint8_t kTcpPsh = 0x08U;
constexpr uint8_t kTcpAck = 0x10U;

constexpr size_t kUsbMuxMru = 16384U;
constexpr size_t kMaxMuxPacketBytes = 262144U;
constexpr size_t kTcpHeaderBytes = 20U;

void WriteU16BE(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[1] = static_cast<uint8_t>(v & 0xFFU);
}

void WriteU32BE(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>((v >> 24) & 0xFFU);
    p[1] = static_cast<uint8_t>((v >> 16) & 0xFFU);
    p[2] = static_cast<uint8_t>((v >> 8) & 0xFFU);
    p[3] = static_cast<uint8_t>(v & 0xFFU);
}

uint16_t ReadU16BE(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]));
}

uint32_t ReadU32BE(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

bool SleepCancel(uint32_t total_ms, const std::atomic<bool>* stop_flag) {
    constexpr uint32_t kSlice = 50U;
    uint32_t waited = 0;
    while (waited < total_ms) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            return false;
        }
        uint32_t step = std::min(kSlice, total_ms - waited);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        waited += step;
    }
    return !(stop_flag && stop_flag->load(std::memory_order_acquire));
}

}  // namespace

UsbmuxLockdownClient::UsbmuxLockdownClient(UsbmuxRawIoCallbacks io) : io_(std::move(io)) {}

UsbmuxLockdownClient::~UsbmuxLockdownClient() {
    CloseTcpConnection();
}

bool UsbmuxLockdownClient::SendMuxPacket(
    uint32_t proto,
    std::span<const uint8_t> sub_header,
    std::span<const uint8_t> payload) {
    if (!io_.bulk_write) return false;

    const size_t mux_hdr_len = (mux_version_ >= 2U) ? 16U : 8U;
    const size_t total_len = mux_hdr_len + sub_header.size() + payload.size();
    std::vector<uint8_t> pkt(total_len, 0);

    WriteU32BE(pkt.data() + 0, proto);
    WriteU32BE(pkt.data() + 4, static_cast<uint32_t>(total_len));
    if (mux_version_ >= 2U) {
        WriteU32BE(pkt.data() + 8, kMuxV2Magic);
        if (proto == kMuxProtoSetup) {
            mux_tx_seq_ = 0;
            mux_rx_seq_ = 0xFFFFU;
        }
        WriteU16BE(pkt.data() + 12, mux_tx_seq_);
        WriteU16BE(pkt.data() + 14, mux_rx_seq_);
        ++mux_tx_seq_;
    }

    if (!sub_header.empty()) {
        std::memcpy(pkt.data() + mux_hdr_len, sub_header.data(), sub_header.size());
    }
    if (!payload.empty()) {
        std::memcpy(pkt.data() + mux_hdr_len + sub_header.size(), payload.data(), payload.size());
    }
    return io_.bulk_write(pkt);
}

bool UsbmuxLockdownClient::SendTcpSegment(uint8_t tcp_flags, std::span<const uint8_t> payload) {
    uint8_t th[kTcpHeaderBytes] = {0};
    WriteU16BE(th + 0, sport_);
    WriteU16BE(th + 2, dport_);
    WriteU32BE(th + 4, tcp_tx_seq_);
    WriteU32BE(th + 8, tcp_rx_ack_);
    th[12] = static_cast<uint8_t>((kTcpHeaderBytes / 4U) << 4);  // Data offset = 5 (20 bytes)
    th[13] = tcp_flags;
    WriteU16BE(th + 14, static_cast<uint16_t>(tcp_tx_win_ >> 8));  // Scaled window per usbmux convention

    if (!SendMuxPacket(kMuxProtoTcp, th, payload)) {
        return false;
    }
    tcp_tx_seq_ += static_cast<uint32_t>(payload.size());
    return true;
}

bool UsbmuxLockdownClient::PumpIncomingOnce(uint32_t timeout_ms, std::string* out_error) {
    if (!io_.bulk_read) {
        if (out_error) *out_error = "Missing USB bulk_read callback";
        return false;
    }

    std::vector<uint8_t> chunk(kUsbMuxMru);
    int n = io_.bulk_read(chunk.data(), chunk.size(), timeout_ms);
    if (n == 0) {
        return true;  // Timeout, no data yet
    }
    if (n < 0) {
        if (out_error) *out_error = "USB bulk IN failed during usbmux handshake";
        return false;
    }

    const uint8_t* pkt_ptr = chunk.data();
    size_t pkt_len = static_cast<size_t>(n);

    if (!mux_reassembly_buf_.empty()) {
        if (mux_reassembly_buf_.size() + pkt_len > kMaxMuxPacketBytes) {
            mux_reassembly_buf_.clear();
            if (out_error) *out_error = "Oversized fragmented usbmux packet";
            return false;
        }
        mux_reassembly_buf_.insert(mux_reassembly_buf_.end(), pkt_ptr, pkt_ptr + pkt_len);
        if (mux_reassembly_buf_.size() >= 8U) {
            uint32_t expected_total = ReadU32BE(mux_reassembly_buf_.data() + 4);
            if (pkt_len < kUsbMuxMru || mux_reassembly_buf_.size() >= expected_total) {
                pkt_ptr = mux_reassembly_buf_.data();
                pkt_len = mux_reassembly_buf_.size();
            } else {
                return true;  // Wait for next USB MRU fragment
            }
        } else {
            return true;
        }
    } else if (pkt_len >= 8U) {
        uint32_t expected_total = ReadU32BE(pkt_ptr + 4);
        if (pkt_len == kUsbMuxMru && pkt_len < expected_total && expected_total <= kMaxMuxPacketBytes) {
            mux_reassembly_buf_.assign(pkt_ptr, pkt_ptr + pkt_len);
            return true;
        }
    }

    std::vector<uint8_t> owned_copy;
    if (!mux_reassembly_buf_.empty()) {
        owned_copy = std::move(mux_reassembly_buf_);
        mux_reassembly_buf_.clear();
        pkt_ptr = owned_copy.data();
        pkt_len = owned_copy.size();
    }

    if (pkt_len < 8U) {
        return true;
    }

    uint32_t proto = ReadU32BE(pkt_ptr + 0);
    uint32_t declared_len = ReadU32BE(pkt_ptr + 4);
    if (declared_len > pkt_len) {
        return true;
    }
    pkt_len = declared_len;

    // Note: While mux_version_ == 0 (waiting for MUX_PROTO_VERSION reply), header is always 8 bytes!
    size_t mux_hdr_len = (mux_version_ >= 2U) ? 16U : 8U;
    if (proto == kMuxProtoVersion && mux_version_ == 0U) {
        mux_hdr_len = 8U;
    }
    if (pkt_len < mux_hdr_len) {
        return true;
    }

    if (mux_version_ >= 2U && pkt_len >= 16U) {
        // Track peer's mux sequence number so our outgoing mux header acknowledges it
        mux_rx_seq_ = ReadU16BE(pkt_ptr + 12);
    }

    const uint8_t* body = pkt_ptr + mux_hdr_len;
    const size_t body_len = pkt_len - mux_hdr_len;

    if (proto == kMuxProtoVersion) {
        if (body_len < 12U) {
            if (out_error) *out_error = "Short MUX_PROTO_VERSION packet";
            return false;
        }
        uint32_t major = ReadU32BE(body + 0);
        if (major != 1U && major != 2U) {
            if (out_error) *out_error = "Unsupported iOS usbmux version: " + std::to_string(major);
            return false;
        }
        mux_version_ = major;
        if (mux_version_ >= 2U) {
            const uint8_t kSetupByte[1] = {0x07U};
            if (!SendMuxPacket(kMuxProtoSetup, {}, kSetupByte)) {
                if (out_error) *out_error = "Failed to send usbmux v2 setup packet";
                return false;
            }
        }
        mux_active_ = true;
        return true;
    }

    if (proto == kMuxProtoControl) {
        // Informational/warning message from iOS mux daemon — safe to ignore
        return true;
    }

    if (proto == kMuxProtoTcp) {
        if (!mux_active_ || body_len < kTcpHeaderBytes) {
            return true;
        }
        uint16_t src_port = ReadU16BE(body + 0);
        uint16_t dst_port = ReadU16BE(body + 2);
        uint32_t seq = ReadU32BE(body + 4);
        uint8_t flags = body[13];
        uint16_t win = ReadU16BE(body + 14);

        if (dst_port != sport_ || src_port != dport_) {
            // Unrelated stale connection from before — politely send anonymous RST so iOS cleans it up
            if ((flags & kTcpRst) == 0) {
                uint8_t rst_th[kTcpHeaderBytes] = {0};
                WriteU16BE(rst_th + 0, dst_port);
                WriteU16BE(rst_th + 2, src_port);
                WriteU32BE(rst_th + 8, seq + 1U);
                rst_th[12] = static_cast<uint8_t>((kTcpHeaderBytes / 4U) << 4);
                rst_th[13] = kTcpRst;
                SendMuxPacket(kMuxProtoTcp, rst_th, {});
            }
            return true;
        }

        tcp_peer_win_ = (static_cast<uint32_t>(win) << 8);
        const uint8_t* tcp_payload = body + kTcpHeaderBytes;
        const size_t tcp_payload_len = body_len - kTcpHeaderBytes;

        if ((flags & kTcpRst) != 0) {
            tcp_connected_ = false;
            tcp_refused_ = true;
            sport_ = 0;
            return true;
        }

        if (!tcp_connected_) {
            if ((flags & (kTcpSyn | kTcpAck)) == (kTcpSyn | kTcpAck)) {
                tcp_tx_seq_ += 1U;
                tcp_rx_ack_ = seq + 1U;
                if (!SendTcpSegment(kTcpAck, {})) {
                    if (out_error) *out_error = "Failed to send TCP ACK during usbmux connect";
                    return false;
                }
                tcp_connected_ = true;
            }
            return true;
        }

        if (tcp_payload_len > 0) {
            tcp_rx_stream_.insert(tcp_rx_stream_.end(), tcp_payload, tcp_payload + tcp_payload_len);
            tcp_rx_ack_ = seq + static_cast<uint32_t>(tcp_payload_len);
            SendTcpSegment(kTcpAck, {});
        }
        if ((flags & kTcpFin) != 0) {
            tcp_rx_ack_ += 1U;
            SendTcpSegment(kTcpAck | kTcpFin, {});
            tcp_connected_ = false;
            sport_ = 0;
        }
    }

    return true;
}

bool UsbmuxLockdownClient::InitializeMuxVersion(
    const std::atomic<bool>* stop_flag,
    std::string* out_error) {
    if (mux_active_) return true;

    mux_version_ = 0;
    mux_tx_seq_ = 0;
    mux_rx_seq_ = 0xFFFFU;
    mux_reassembly_buf_.clear();

    // Send MUX_PROTO_VERSION advertising major=2, minor=0 (12-byte version_header)
    uint8_t vh[12] = {0};
    WriteU32BE(vh + 0, 2U);
    WriteU32BE(vh + 4, 0U);
    WriteU32BE(vh + 8, 0U);

    if (!SendMuxPacket(kMuxProtoVersion, vh, {})) {
        if (out_error) *out_error = "Failed to send initial usbmux version packet";
        return false;
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    while (std::chrono::steady_clock::now() < deadline) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            if (out_error) *out_error = "Cancelled during usbmux version negotiation";
            return false;
        }
        if (!PumpIncomingOnce(150, out_error)) {
            return false;
        }
        if (mux_active_) {
            return true;
        }
    }

    if (out_error && out_error->empty()) {
        *out_error = "Timed out waiting for iOS usbmux version response";
    }
    return false;
}

bool UsbmuxLockdownClient::OpenTcpConnection(
    uint16_t dst_port,
    const std::atomic<bool>* stop_flag,
    std::string* out_error) {
    if (!mux_active_ && !InitializeMuxVersion(stop_flag, out_error)) {
        return false;
    }
    CloseTcpConnection();

    sport_ = next_sport_++;
    if (next_sport_ > 65000U) next_sport_ = 49152U;
    dport_ = dst_port;
    tcp_tx_seq_ = 0;
    tcp_rx_ack_ = 0;
    tcp_connected_ = false;
    tcp_refused_ = false;
    tcp_rx_stream_.clear();

    if (!SendTcpSegment(kTcpSyn, {})) {
        if (out_error) *out_error = "Failed to send usbmux TCP SYN to port " + std::to_string(dst_port);
        sport_ = 0;
        return false;
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    while (std::chrono::steady_clock::now() < deadline) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            CloseTcpConnection();
            if (out_error) *out_error = "Cancelled during lockdownd TCP connect";
            return false;
        }
        if (!PumpIncomingOnce(150, out_error)) {
            sport_ = 0;
            return false;
        }
        if (tcp_connected_) {
            return true;
        }
        if (tcp_refused_) {
            if (out_error) *out_error = "iOS device refused connection on port " + std::to_string(dst_port);
            return false;
        }
    }

    CloseTcpConnection();
    if (out_error && out_error->empty()) {
        *out_error = "Timed out connecting to iOS lockdownd (port " + std::to_string(dst_port) + ")";
    }
    return false;
}

bool UsbmuxLockdownClient::ExchangePlist(
    const LockdownPlistDict& request,
    LockdownPlistDict& out_response,
    uint32_t timeout_ms,
    const std::atomic<bool>* stop_flag,
    std::string* out_error) {
    if (!tcp_connected_) {
        if (out_error) *out_error = "usbmux TCP connection is not open";
        return false;
    }

    std::vector<uint8_t> wire = FrameLockdownPacket(request);
    // Chunk into safe segments (<= 8192 bytes per TCP segment)
    constexpr size_t kMaxSegPayload = 8192U;
    for (size_t off = 0; off < wire.size(); off += kMaxSegPayload) {
        size_t chunk_len = std::min(kMaxSegPayload, wire.size() - off);
        if (!SendTcpSegment(kTcpAck | kTcpPsh, std::span<const uint8_t>(wire.data() + off, chunk_len))) {
            if (out_error) *out_error = "Failed to send lockdownd plist request over usbmux";
            return false;
        }
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            if (out_error) *out_error = "Cancelled while waiting for lockdownd response";
            return false;
        }
        std::string parse_err;
        if (TryPopLockdownPacket(tcp_rx_stream_, out_response, &parse_err)) {
            return true;
        }
        if (!parse_err.empty()) {
            if (out_error) *out_error = parse_err;
            return false;
        }
        if (!tcp_connected_) {
            if (out_error) *out_error = "lockdownd closed TCP connection before replying";
            return false;
        }
        if (!PumpIncomingOnce(150, out_error)) {
            return false;
        }
    }

    if (out_error && out_error->empty()) {
        *out_error = "Timed out waiting for iOS lockdownd plist response";
    }
    return false;
}

void UsbmuxLockdownClient::CloseTcpConnection() {
    if (sport_ != 0 && mux_active_) {
        SendTcpSegment(kTcpRst | kTcpAck, {});
    }
    tcp_connected_ = false;
    sport_ = 0;
    dport_ = 0;
    tcp_rx_stream_.clear();
}

bool IsAppleMobileDeviceServiceRunning() {
#ifdef _WIN32
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, GENERIC_READ);
    if (!scm) return false;
    bool running = false;
    // Check both classic iTunes service name and modern Microsoft Store Apple Devices service names
    const wchar_t* kDaemonNames[] = {
        L"Apple Mobile Device Service",
        L"AppleMobileDeviceService",
    };
    for (const wchar_t* name : kDaemonNames) {
        SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_QUERY_STATUS);
        if (svc) {
            SERVICE_STATUS ss{};
            if (QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_RUNNING) {
                running = true;
            }
            CloseServiceHandle(svc);
            if (running) break;
        }
    }
    CloseServiceHandle(scm);
    return running;
#else
    return false;
#endif
}

StandalonePairOutcome RunLockdownTrustHandshake(
    UsbmuxLockdownClient& mux_client,
    std::string_view udid,
    const std::atomic<bool>* stop_flag,
    const StandalonePairLogFn& on_log,
    std::string* out_error,
    const std::function<bool(
        std::span<const uint8_t> dev_pub_pem,
        std::string_view buid,
        std::string_view hid,
        IosPairRecord& out_rec,
        std::string* err)>& custom_cert_gen) {
    auto emit_log = [&](std::string_view msg) {
        if (on_log) on_log(msg);
    };

    if (!mux_client.OpenTcpConnection(UsbmuxLockdownClient::kLockdowndPort, stop_flag, out_error)) {
        return (stop_flag && stop_flag->load(std::memory_order_acquire))
                   ? StandalonePairOutcome::Cancelled
                   : StandalonePairOutcome::UsbOrProtocolError;
    }

    // 1. QueryType -> confirm "com.apple.mobile.lockdown"
    {
        LockdownPlistDict req;
        req["Label"] = LockdownPlistNode("TJCapForiOS");
        req["Request"] = LockdownPlistNode("QueryType");
        LockdownPlistDict resp;
        if (!mux_client.ExchangePlist(req, resp, 4000, stop_flag, out_error)) {
            mux_client.CloseTcpConnection();
            return (stop_flag && stop_flag->load(std::memory_order_acquire))
                       ? StandalonePairOutcome::Cancelled
                       : StandalonePairOutcome::UsbOrProtocolError;
        }
        LockdownPlistNode rnode(resp);
        std::string ltype = rnode.GetString("Type");
        if (!ltype.empty() && ltype != "com.apple.mobile.lockdown") {
            mux_client.CloseTcpConnection();
            if (out_error) *out_error = "Device is not in normal lockdown mode (Type=" + ltype + ")";
            return StandalonePairOutcome::UsbOrProtocolError;
        }
    }

    std::string system_buid = LoadOrCreatePersistentSystemBuid();

    // 2. Fast-path: If we already have a cached PairRecord for this UDID, verify it via StartSession!
    if (auto cached = LoadCachedPairRecordForUdid(udid)) {
        LockdownPlistDict sreq;
        sreq["Label"] = LockdownPlistNode("TJCapForiOS");
        sreq["Request"] = LockdownPlistNode("StartSession");
        sreq["HostID"] = LockdownPlistNode(cached->host_id);
        sreq["SystemBUID"] = LockdownPlistNode(cached->system_buid);

        LockdownPlistDict sresp;
        if (mux_client.ExchangePlist(sreq, sresp, 4000, stop_flag, out_error)) {
            LockdownPlistNode snode(sresp);
            std::string err_code = snode.GetString("Error");
            if (err_code.empty() && !snode.GetString("SessionID").empty()) {
                // Device confirmed our HostID is trusted! Note: if EnableSessionSSL is true, lockdownd
                // immediately expects a TLS ClientHello on this TCP socket, so we cleanly close the TCP
                // connection right away rather than sending plaintext over it.
                mux_client.CloseTcpConnection();
                emit_log("[Pair] Verified existing iOS trust session (no iTunes required).");
                return StandalonePairOutcome::PairedAndVerified;
            }
            if (err_code == "InvalidHostID" || err_code == "MissingPairRecord" || err_code == "InvalidPairRecord") {
                DeleteCachedPairRecordForUdid(udid);
            }
        }
        // Reconnect cleanly for fresh pairing
        mux_client.CloseTcpConnection();
        if (!mux_client.OpenTcpConnection(UsbmuxLockdownClient::kLockdowndPort, stop_flag, out_error)) {
            return StandalonePairOutcome::UsbOrProtocolError;
        }
    }

    // 3. Query DevicePublicKey & WiFiAddress (retrying if screen is currently locked with PasswordProtected)
    std::vector<uint8_t> dev_pub_pem;
    std::string wifi_mac;
    bool notified_unlock = false;

    for (int attempt = 0; attempt < 30; ++attempt) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            mux_client.CloseTcpConnection();
            return StandalonePairOutcome::Cancelled;
        }

        LockdownPlistDict greq;
        greq["Label"] = LockdownPlistNode("TJCapForiOS");
        greq["Request"] = LockdownPlistNode("GetValue");
        greq["Key"] = LockdownPlistNode("DevicePublicKey");

        LockdownPlistDict gresp;
        if (!mux_client.ExchangePlist(greq, gresp, 4000, stop_flag, out_error)) {
            mux_client.CloseTcpConnection();
            return StandalonePairOutcome::UsbOrProtocolError;
        }

        LockdownPlistNode gnode(gresp);
        std::string gerr = gnode.GetString("Error");
        dev_pub_pem = gnode.GetData("Value");
        if (gerr.empty() && !dev_pub_pem.empty()) {
            break;
        }
        if (gerr == "PasswordProtected") {
            if (!notified_unlock) {
                emit_log("[Pair] iPhone/iPad screen is locked — please unlock your device to continue pairing...");
                notified_unlock = true;
            }
            if (!SleepCancel(1500, stop_flag)) {
                mux_client.CloseTcpConnection();
                return StandalonePairOutcome::Cancelled;
            }
            continue;
        }
        mux_client.CloseTcpConnection();
        if (out_error) *out_error = "lockdownd GetValue(DevicePublicKey) failed: " + gerr;
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    if (dev_pub_pem.empty()) {
        mux_client.CloseTcpConnection();
        if (out_error) *out_error = "Timed out waiting for iOS device to be unlocked (PasswordProtected).";
        return StandalonePairOutcome::DeviceLockedOrTimeout;
    }

    {
        LockdownPlistDict wreq;
        wreq["Label"] = LockdownPlistNode("TJCapForiOS");
        wreq["Request"] = LockdownPlistNode("GetValue");
        wreq["Key"] = LockdownPlistNode("WiFiAddress");
        LockdownPlistDict wresp;
        if (mux_client.ExchangePlist(wreq, wresp, 2500, stop_flag, nullptr)) {
            wifi_mac = LockdownPlistNode(wresp).GetString("Value");
        }
    }

    // Inform iOS of our UntrustedHostBUID before sending Pair (matches usbmuxd preflight for iOS 7+)
    {
        LockdownPlistDict ureq;
        ureq["Label"] = LockdownPlistNode("TJCapForiOS");
        ureq["Request"] = LockdownPlistNode("SetValue");
        ureq["Key"] = LockdownPlistNode("UntrustedHostBUID");
        ureq["Value"] = LockdownPlistNode(system_buid);
        LockdownPlistDict uresp;
        mux_client.ExchangePlist(ureq, uresp, 2500, stop_flag, nullptr);
    }

    // 4. Generate X.509v3 Root/Host/Device certificates for this iPhone/iPad
    IosPairRecord record;
    std::string host_id = DeriveDefaultHostIdFromBuid(system_buid);
    bool cert_ok = custom_cert_gen
                       ? custom_cert_gen(dev_pub_pem, system_buid, host_id, record, out_error)
                       : GenerateIosPairRecordForDevice(dev_pub_pem, system_buid, host_id, record, out_error);
    if (!cert_ok) {
        mux_client.CloseTcpConnection();
        return StandalonePairOutcome::UsbOrProtocolError;
    }
    record.wifi_mac_address = wifi_mac;

    // 5. Send Request="Pair" with ExtendedPairingErrors=true to pop up "Trust This Computer?" on iPhone!
    bool notified_trust_prompt = false;
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            mux_client.CloseTcpConnection();
            return StandalonePairOutcome::Cancelled;
        }

        if (!mux_client.IsTcpConnected() &&
            !mux_client.OpenTcpConnection(UsbmuxLockdownClient::kLockdowndPort, stop_flag, out_error)) {
            return StandalonePairOutcome::UsbOrProtocolError;
        }

        LockdownPlistDict opts;
        opts["ExtendedPairingErrors"] = LockdownPlistNode(true);

        LockdownPlistDict preq;
        preq["Label"] = LockdownPlistNode("TJCapForiOS");
        preq["Request"] = LockdownPlistNode("Pair");
        preq["PairRecord"] = LockdownPlistNode(record.ToRequestPlistDict());
        preq["ProtocolVersion"] = LockdownPlistNode("2");
        preq["PairingOptions"] = LockdownPlistNode(std::move(opts));

        LockdownPlistDict presp;
        if (!mux_client.ExchangePlist(preq, presp, 6000, stop_flag, out_error)) {
            mux_client.CloseTcpConnection();
            return (stop_flag && stop_flag->load(std::memory_order_acquire))
                       ? StandalonePairOutcome::Cancelled
                       : StandalonePairOutcome::UsbOrProtocolError;
        }

        LockdownPlistNode pnode(presp);
        std::string perr = pnode.GetString("Error");
        if (perr.empty()) {
            record.escrow_bag = pnode.GetData("EscrowBag");
            SaveCachedPairRecordForUdid(udid, record, nullptr);

            // Verify newly paired record with StartSession so iOS marks TrustedHostAttached = true!
            LockdownPlistDict sreq;
            sreq["Label"] = LockdownPlistNode("TJCapForiOS");
            sreq["Request"] = LockdownPlistNode("StartSession");
            sreq["HostID"] = LockdownPlistNode(record.host_id);
            sreq["SystemBUID"] = LockdownPlistNode(record.system_buid);
            LockdownPlistDict sresp;
            mux_client.ExchangePlist(sreq, sresp, 4000, stop_flag, nullptr);

            mux_client.CloseTcpConnection();
            emit_log("[Pair] Trust pairing succeeded! Saved persistent PairRecord (no iTunes needed).");
            return StandalonePairOutcome::PairedAndVerified;
        }

        if (perr == "UserDeniedPairing") {
            mux_client.CloseTcpConnection();
            if (out_error) {
                *out_error = "User tapped 'Don't Trust' on iPhone/iPad (UserDeniedPairing). Re-plug USB and tap 'Trust'.";
            }
            return StandalonePairOutcome::UserDeniedTrust;
        }

        if (perr == "PairingDialogResponsePending" || perr == "PasswordProtected" || perr == "EscrowLocked") {
            if (!notified_trust_prompt) {
                emit_log("[Pair] Sent 'Trust This Computer?' prompt to iPhone/iPad — tap 'Trust' and enter your passcode on the device...");
                notified_trust_prompt = true;
            }
            if (!SleepCancel(1500, stop_flag)) {
                mux_client.CloseTcpConnection();
                return StandalonePairOutcome::Cancelled;
            }
            continue;
        }

        mux_client.CloseTcpConnection();
        if (out_error) {
            *out_error = "iOS lockdownd Pair failed (" + perr + "). Unlock iPhone and tap 'Trust'.";
        }
        return StandalonePairOutcome::UsbOrProtocolError;
    }

    mux_client.CloseTcpConnection();
    if (out_error) {
        *out_error = "Timed out waiting for 'Trust This Computer?' confirmation on iPhone/iPad.";
    }
    return StandalonePairOutcome::DeviceLockedOrTimeout;
}

}  // namespace ios_vcam

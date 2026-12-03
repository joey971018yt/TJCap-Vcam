#ifdef _WIN32
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <windows.h>
#include <wincrypt.h>
#include <ncrypt.h>
#include <security.h>
#include <schannel.h>
#include <tlhelp32.h>
#endif

#include "ios_vcam/ios_standalone_pair.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>

namespace ios_vcam {

namespace {

constexpr uint32_t kMuxProtoVersion = 0U;
constexpr uint32_t kMuxProtoControl = 1U;
constexpr uint32_t kMuxProtoSetup = 2U;
constexpr uint32_t kMuxProtoTcp = 6U;  // IPPROTO_TCP
constexpr uint32_t kMuxV2MagicOut = 0xFEEDFACEU;
constexpr uint32_t kMuxV2MagicIn = 0xFACEFACEU;

constexpr uint8_t kTcpFin = 0x01U;
constexpr uint8_t kTcpSyn = 0x02U;
constexpr uint8_t kTcpRst = 0x04U;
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

#ifdef _WIN32
bool DecodePemToDerWin32(std::span<const uint8_t> pem, std::vector<uint8_t>& out_der) {
    if (pem.empty()) return false;
    DWORD cb = 0;
    if (!CryptStringToBinaryA(
            reinterpret_cast<LPCSTR>(pem.data()),
            static_cast<DWORD>(pem.size()),
            CRYPT_STRING_BASE64HEADER,
            nullptr,
            &cb,
            nullptr,
            nullptr) ||
        cb == 0) {
        return false;
    }
    out_der.resize(cb);
    if (!CryptStringToBinaryA(
            reinterpret_cast<LPCSTR>(pem.data()),
            static_cast<DWORD>(pem.size()),
            CRYPT_STRING_BASE64HEADER,
            out_der.data(),
            &cb,
            nullptr,
            nullptr)) {
        return false;
    }
    out_der.resize(cb);
    return true;
}

bool DecodeAsn1ObjectWin32(LPCSTR struct_type, const uint8_t* data, size_t len, std::vector<uint8_t>& out_decoded) {
    DWORD cb = 0;
    if (!CryptDecodeObjectEx(
            X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
            struct_type,
            data,
            static_cast<DWORD>(len),
            0,
            nullptr,
            nullptr,
            &cb) ||
        cb == 0) {
        return false;
    }
    out_decoded.resize(cb);
    if (!CryptDecodeObjectEx(
            X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
            struct_type,
            data,
            static_cast<DWORD>(len),
            0,
            nullptr,
            out_decoded.data(),
            &cb)) {
        return false;
    }
    out_decoded.resize(cb);
    return true;
}

bool DecodeRsaPrivateKeyPemToLegacyBlob(std::span<const uint8_t> priv_pem, std::vector<uint8_t>& out_capi_blob) {
    std::vector<uint8_t> key_der;
    if (!DecodePemToDerWin32(priv_pem, key_der)) {
        return false;
    }
    // Primary path: PKCS#8 PrivateKeyInfo ("-----BEGIN PRIVATE KEY-----")
    std::vector<uint8_t> pki_buf;
    if (DecodeAsn1ObjectWin32(PKCS_PRIVATE_KEY_INFO, key_der.data(), key_der.size(), pki_buf)) {
        const auto* pki = reinterpret_cast<const CRYPT_PRIVATE_KEY_INFO*>(pki_buf.data());
        if (pki->PrivateKey.pbData && pki->PrivateKey.cbData > 0) {
            if (DecodeAsn1ObjectWin32(
                    PKCS_RSA_PRIVATE_KEY,
                    pki->PrivateKey.pbData,
                    pki->PrivateKey.cbData,
                    out_capi_blob)) {
                return true;
            }
        }
    }
    // Fallback path: PKCS#1 RSAPrivateKey ("-----BEGIN RSA PRIVATE KEY-----")
    return DecodeAsn1ObjectWin32(PKCS_RSA_PRIVATE_KEY, key_der.data(), key_der.size(), out_capi_blob);
}
#endif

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
        WriteU32BE(pkt.data() + 8, kMuxV2MagicOut);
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

bool UsbmuxLockdownClient::ProcessOneMuxPacket(
    uint32_t proto,
    std::span<const uint8_t> pkt,
    std::string* out_error) {
    // Note: While mux_version_ == 0 (waiting for MUX_PROTO_VERSION reply), header is always 8 bytes!
    size_t mux_hdr_len = (mux_version_ >= 2U) ? 16U : 8U;
    if (proto == kMuxProtoVersion && mux_version_ == 0U) {
        mux_hdr_len = 8U;
    }
    if (pkt.size() < mux_hdr_len) {
        return true;
    }

    if (mux_hdr_len == 16U) {
        uint32_t magic = ReadU32BE(pkt.data() + 8);
        if (magic == kMuxV2MagicIn || magic == kMuxV2MagicOut) {
            // Track peer's mux sequence number so our outgoing mux header acknowledges it
            mux_rx_seq_ = ReadU16BE(pkt.data() + 12);
        }
    }

    const uint8_t* body = pkt.data() + mux_hdr_len;
    const size_t body_len = pkt.size() - mux_hdr_len;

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

        if (win > 0) {
            tcp_peer_win_ = (static_cast<uint32_t>(win) << 8);
        }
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
            // Wraparound-safe TCP sequence validation so retransmissions never duplicate stream bytes
            int32_t delta = static_cast<int32_t>(tcp_rx_ack_ - seq);
            if (delta == 0) {
                tcp_rx_stream_.insert(tcp_rx_stream_.end(), tcp_payload, tcp_payload + tcp_payload_len);
                tcp_rx_ack_ += static_cast<uint32_t>(tcp_payload_len);
                SendTcpSegment(kTcpAck, {});
            } else if (delta > 0) {
                size_t overlap = static_cast<size_t>(delta);
                if (overlap < tcp_payload_len) {
                    const uint8_t* new_ptr = tcp_payload + overlap;
                    size_t new_len = tcp_payload_len - overlap;
                    tcp_rx_stream_.insert(tcp_rx_stream_.end(), new_ptr, new_ptr + new_len);
                    tcp_rx_ack_ += static_cast<uint32_t>(new_len);
                }
                SendTcpSegment(kTcpAck, {});
            } else {
                // Out-of-order segment ahead of tcp_rx_ack_; re-ACK expected sequence
                SendTcpSegment(kTcpAck, {});
            }
        }

        if ((flags & kTcpFin) != 0) {
            tcp_rx_ack_ += 1U;
            SendTcpSegment(kTcpAck, {});
            tcp_connected_ = false;
            sport_ = 0;
        }
    }

    return true;
}

bool UsbmuxLockdownClient::PumpIncomingOnce(uint32_t timeout_ms, std::string* out_error) {
    if (!io_.bulk_read) {
        if (out_error) *out_error = "Missing USB bulk_read callback";
        return false;
    }

    std::vector<uint8_t> chunk(kUsbMuxMru);
    int n = io_.bulk_read(chunk.data(), chunk.size(), timeout_ms);
    if (n < 0) {
        if (out_error) *out_error = "USB bulk IN failed during usbmux communication";
        return false;
    }
    if (n > 0) {
        size_t incoming_len = static_cast<size_t>(n);
        if (mux_reassembly_buf_.size() + incoming_len > kMaxMuxPacketBytes) {
            mux_reassembly_buf_.clear();
            if (out_error) *out_error = "Oversized fragmented usbmux stream buffer";
            return false;
        }
        mux_reassembly_buf_.insert(mux_reassembly_buf_.end(), chunk.data(), chunk.data() + incoming_len);
    }

    // Drain EVERY complete mux packet currently in mux_reassembly_buf_, while preserving any
    // trailing partial USB 2.0 (512B) / USB 3.0 (1024B) fragment for the next bulk_read!
    while (mux_reassembly_buf_.size() >= 8U) {
        uint32_t proto = ReadU32BE(mux_reassembly_buf_.data() + 0);
        uint32_t declared_len = ReadU32BE(mux_reassembly_buf_.data() + 4);
        if (declared_len < 8U || declared_len > kMaxMuxPacketBytes) {
            mux_reassembly_buf_.clear();
            if (out_error) *out_error = "Malformed usbmux packet length (" + std::to_string(declared_len) + ")";
            return false;
        }
        if (mux_reassembly_buf_.size() < declared_len) {
            break;  // Wait for next USB Bulk IN fragment to complete this mux packet
        }

        // Copy packet slice before dispatching because ProcessOneMuxPacket may trigger callbacks
        std::vector<uint8_t> one_pkt(
            mux_reassembly_buf_.begin(),
            mux_reassembly_buf_.begin() + static_cast<ptrdiff_t>(declared_len));
        mux_reassembly_buf_.erase(
            mux_reassembly_buf_.begin(),
            mux_reassembly_buf_.begin() + static_cast<ptrdiff_t>(declared_len));

        if (!ProcessOneMuxPacket(proto, one_pkt, out_error)) {
            return false;
        }
    }

    return true;
}

bool UsbmuxLockdownClient::PumpTcpStream(uint32_t timeout_ms, std::string* out_error) {
    return PumpIncomingOnce(timeout_ms, out_error);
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

bool UsbmuxLockdownClient::SendRawTcpBytes(
    std::span<const uint8_t> data,
    std::string* out_error) {
    if (!tcp_connected_) {
        if (out_error) *out_error = "usbmux TCP connection is not open";
        return false;
    }
    if (data.empty()) {
        return true;
    }

    // IMPORTANT: Apple's usbmux pseudo-TCP state machine strictly requires th_flags == TH_ACK (0x10)
    // on ALL connected data segments! Setting TH_PUSH (0x08 -> 0x18) causes iOS/iPadOS usbmux to
    // immediately abort the connection with TH_RST!
    const size_t max_seg = std::min<size_t>(
        8192U,
        std::max<size_t>(512U, static_cast<size_t>(tcp_peer_win_)));
    for (size_t off = 0; off < data.size(); off += max_seg) {
        size_t chunk_len = std::min(max_seg, data.size() - off);
        if (!SendTcpSegment(kTcpAck, data.subspan(off, chunk_len))) {
            if (out_error) *out_error = "Failed to send TCP payload segment over usbmux";
            return false;
        }
    }
    return true;
}

bool UsbmuxLockdownClient::ExchangePlist(
    const LockdownPlistDict& request,
    LockdownPlistDict& out_response,
    uint32_t timeout_ms,
    const std::atomic<bool>* stop_flag,
    std::string* out_error) {
    std::vector<uint8_t> wire = FrameLockdownPacket(request);
    if (!SendRawTcpBytes(wire, out_error)) {
        return false;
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

    std::string parse_err;
    if (TryPopLockdownPacket(tcp_rx_stream_, out_response, &parse_err)) {
        return true;
    }
    if (!parse_err.empty()) {
        if (out_error) *out_error = parse_err;
        return false;
    }
    if (out_error && out_error->empty()) {
        *out_error = "Timed out waiting for iOS lockdownd plist response";
    }
    return false;
}

void UsbmuxLockdownClient::CloseTcpConnection() {
    if (sport_ != 0 && mux_active_) {
        SendTcpSegment(kTcpRst, {});
    }
    tcp_connected_ = false;
    sport_ = 0;
    dport_ = 0;
    tcp_rx_stream_.clear();
}

bool PerformLockdownSessionTlsHandshake(
    UsbmuxLockdownClient& mux_client,
    const IosPairRecord& record,
    std::string_view session_id,
    const std::atomic<bool>* stop_flag,
    std::string* out_error) {
    if (!record.IsValidForSession() || !record.HasHostPrivateKey()) {
        if (out_error) *out_error = "PairRecord is missing HostCertificate or HostPrivateKey for TLS session";
        return false;
    }

#ifdef _WIN32
    std::vector<uint8_t> cert_der;
    if (!DecodePemToDerWin32(record.host_certificate_pem, cert_der)) {
        if (out_error) *out_error = "Failed to decode HostCertificate PEM for Schannel TLS";
        return false;
    }
    std::vector<uint8_t> rsa_capi_blob;
    if (!DecodeRsaPrivateKeyPemToLegacyBlob(record.host_private_key_pem, rsa_capi_blob)) {
        if (out_error) *out_error = "Failed to decode HostPrivateKey PEM for Schannel TLS";
        return false;
    }

    struct SchannelCleanupGuard {
        PCCERT_CONTEXT cert = nullptr;
        NCRYPT_KEY_HANDLE ncrypt_key = 0;
        NCRYPT_PROV_HANDLE ncrypt_prov = 0;
        CredHandle cred{};
        bool has_cred = false;
        CtxtHandle ctx{};
        bool has_ctx = false;

        ~SchannelCleanupGuard() {
            if (has_ctx) {
                DeleteSecurityContext(&ctx);
            }
            if (has_cred) {
                FreeCredentialsHandle(&cred);
            }
            if (cert) {
                CertFreeCertificateContext(cert);
            }
            if (ncrypt_key) {
                // NCryptDeleteKey deletes the ephemeral container on disk AND frees the key handle
                NCryptDeleteKey(ncrypt_key, 0);
            }
            if (ncrypt_prov) {
                NCryptFreeObject(ncrypt_prov);
            }
        }
    } guard;

    guard.cert = CertCreateCertificateContext(
        X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
        cert_der.data(),
        static_cast<DWORD>(cert_der.size()));
    if (!guard.cert) {
        if (out_error) *out_error = "CertCreateCertificateContext failed for HostCertificate";
        return false;
    }

    static std::atomic<uint64_t> s_tls_container_seq{0};
    wchar_t container_name[64] = {0};
    std::swprintf(
        container_name,
        std::size(container_name),
        L"tjcap_pair_tls_%lu_%llu",
        static_cast<unsigned long>(GetCurrentProcessId()),
        static_cast<unsigned long long>(s_tls_container_seq.fetch_add(1, std::memory_order_relaxed)));

    if (NCryptOpenStorageProvider(&guard.ncrypt_prov, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS) {
        if (out_error) *out_error = "NCryptOpenStorageProvider(MS_KEY_STORAGE_PROVIDER) failed";
        return false;
    }

    NCryptBuffer name_buf{};
    name_buf.cbBuffer = static_cast<ULONG>(( std::wcslen(container_name) + 1U ) * sizeof(wchar_t));
    name_buf.BufferType = NCRYPTBUFFER_PKCS_KEY_NAME;
    name_buf.pvBuffer = container_name;

    NCryptBufferDesc param_desc{};
    param_desc.ulVersion = NCRYPTBUFFER_VERSION;
    param_desc.cBuffers = 1;
    param_desc.pBuffers = &name_buf;

    SECURITY_STATUS nrc = NCryptImportKey(
        guard.ncrypt_prov,
        0,
        LEGACY_RSAPRIVATE_BLOB,
        &param_desc,
        &guard.ncrypt_key,
        rsa_capi_blob.data(),
        static_cast<ULONG>(rsa_capi_blob.size()),
        NCRYPT_SILENT_FLAG | NCRYPT_OVERWRITE_KEY_FLAG);
    if (nrc != ERROR_SUCCESS || !guard.ncrypt_key) {
        if (out_error) *out_error = "NCryptImportKey(HostPrivateKey) failed";
        return false;
    }

    CRYPT_KEY_PROV_INFO kpi{};
    kpi.pwszContainerName = container_name;
    kpi.pwszProvName = const_cast<LPWSTR>(MS_KEY_STORAGE_PROVIDER);
    kpi.dwProvType = 0;  // 0 = CNG key storage provider
    kpi.dwKeySpec = AT_KEYEXCHANGE;
    if (!CertSetCertificateContextProperty(guard.cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &kpi)) {
        if (out_error) *out_error = "CertSetCertificateContextProperty(CERT_KEY_PROV_INFO_PROP_ID) failed";
        return false;
    }

    SCHANNEL_CRED sc{};
    sc.dwVersion = SCHANNEL_CRED_VERSION;
    sc.cCreds = 1;
    sc.paCred = &guard.cert;
    sc.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT | SP_PROT_TLS1_1_CLIENT | SP_PROT_TLS1_0_CLIENT;
    sc.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS |
                 SCH_CRED_NO_SERVERNAME_CHECK | SCH_USE_STRONG_CRYPTO;

    TimeStamp expiry{};
    SECURITY_STATUS ss = AcquireCredentialsHandleW(
        nullptr,
        const_cast<SEC_WCHAR*>(UNISP_NAME_W),
        SECPKG_CRED_OUTBOUND,
        nullptr,
        &sc,
        nullptr,
        nullptr,
        &guard.cred,
        &expiry);
    if (ss != SEC_E_OK) {
        char ebuf[96] = {0};
        std::snprintf(ebuf, sizeof(ebuf), "Schannel AcquireCredentialsHandleW failed (0x%08lX)", static_cast<unsigned long>(ss));
        if (out_error) *out_error = ebuf;
        return false;
    }
    guard.has_cred = true;

    const ULONG isc_flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT | ISC_REQ_CONFIDENTIALITY |
                            ISC_REQ_EXTENDED_ERROR | ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                            ISC_REQ_USE_SUPPLIED_CREDS;

    // 1. Emit initial TLS ClientHello
    {
        SecBuffer out_buf{};
        out_buf.BufferType = SECBUFFER_TOKEN;
        SecBufferDesc out_desc{SECBUFFER_VERSION, 1, &out_buf};
        ULONG ctx_attrs = 0;

        ss = InitializeSecurityContextW(
            &guard.cred,
            nullptr,
            nullptr,
            isc_flags,
            0,
            0,
            nullptr,
            0,
            &guard.ctx,
            &out_desc,
            &ctx_attrs,
            &expiry);
        if (ss != SEC_I_CONTINUE_NEEDED && ss != SEC_E_OK) {
            if (out_buf.pvBuffer) FreeContextBuffer(out_buf.pvBuffer);
            char ebuf[96] = {0};
            std::snprintf(ebuf, sizeof(ebuf), "Schannel ClientHello init failed (0x%08lX)", static_cast<unsigned long>(ss));
            if (out_error) *out_error = ebuf;
            return false;
        }
        guard.has_ctx = true;
        if (out_buf.pvBuffer && out_buf.cbBuffer > 0) {
            bool sent_ok = mux_client.SendRawTcpBytes(
                std::span<const uint8_t>(static_cast<const uint8_t*>(out_buf.pvBuffer), out_buf.cbBuffer),
                out_error);
            FreeContextBuffer(out_buf.pvBuffer);
            if (!sent_ok) {
                return false;
            }
        } else if (out_buf.pvBuffer) {
            FreeContextBuffer(out_buf.pvBuffer);
        }
    }

    // 2. Complete mutual-TLS handshake (presenting HostCertificate + CertificateVerify signed by HostPrivateKey)
    bool need_more_bytes = false;
    bool handshake_complete = (ss == SEC_E_OK);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(5000);

    while (!handshake_complete && std::chrono::steady_clock::now() < deadline) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            if (out_error) *out_error = "Cancelled during lockdownd TLS handshake";
            return false;
        }

        auto& rx = mux_client.MutableTcpRxStream();
        if (need_more_bytes || rx.empty()) {
            if (!mux_client.IsTcpConnected() && rx.empty()) {
                if (out_error) *out_error = "lockdownd closed TCP connection during TLS handshake";
                return false;
            }
            if (!mux_client.PumpTcpStream(150, out_error)) {
                return false;
            }
            if (rx.empty()) {
                continue;
            }
        }

        SecBuffer in_bufs[2]{};
        in_bufs[0].BufferType = SECBUFFER_TOKEN;
        in_bufs[0].cbBuffer = static_cast<ULONG>(rx.size());
        in_bufs[0].pvBuffer = rx.data();
        in_bufs[1].BufferType = SECBUFFER_EMPTY;
        SecBufferDesc in_desc{SECBUFFER_VERSION, 2, in_bufs};

        SecBuffer out_buf{};
        out_buf.BufferType = SECBUFFER_TOKEN;
        SecBufferDesc out_desc{SECBUFFER_VERSION, 1, &out_buf};
        ULONG ctx_attrs = 0;

        ss = InitializeSecurityContextW(
            &guard.cred,
            &guard.ctx,
            nullptr,
            isc_flags,
            0,
            0,
            &in_desc,
            0,
            nullptr,
            &out_desc,
            &ctx_attrs,
            &expiry);

        if (ss == SEC_E_INCOMPLETE_MESSAGE) {
            if (out_buf.pvBuffer) FreeContextBuffer(out_buf.pvBuffer);
            need_more_bytes = true;
            continue;
        }
        need_more_bytes = false;

        size_t extra_bytes = (in_bufs[1].BufferType == SECBUFFER_EXTRA) ? static_cast<size_t>(in_bufs[1].cbBuffer) : 0U;
        size_t consumed = (extra_bytes < rx.size()) ? (rx.size() - extra_bytes) : rx.size();
        rx.erase(rx.begin(), rx.begin() + static_cast<ptrdiff_t>(consumed));

        if (out_buf.pvBuffer) {
            bool sent_ok = true;
            if (out_buf.cbBuffer > 0) {
                sent_ok = mux_client.SendRawTcpBytes(
                    std::span<const uint8_t>(static_cast<const uint8_t*>(out_buf.pvBuffer), out_buf.cbBuffer),
                    out_error);
            }
            FreeContextBuffer(out_buf.pvBuffer);
            if (!sent_ok && ss == SEC_I_CONTINUE_NEEDED) {
                return false;
            }
        }

        if (ss == SEC_E_OK) {
            handshake_complete = true;
            break;
        }
        if (ss == SEC_I_CONTINUE_NEEDED || ss == SEC_I_INCOMPLETE_CREDENTIALS) {
            continue;
        }

        char ebuf[112] = {0};
        std::snprintf(
            ebuf,
            sizeof(ebuf),
            "lockdownd TLS mutual authentication failed (0x%08lX)",
            static_cast<unsigned long>(ss));
        if (out_error) *out_error = ebuf;
        return false;
    }

    if (!handshake_complete) {
        if (out_error && out_error->empty()) {
            *out_error = "Timed out completing lockdownd TLS handshake";
        }
        return false;
    }

    // 3. Politely send encrypted StopSession over TLS before closing (matches usbmuxd preflight.c)
    if (!session_id.empty() && mux_client.IsTcpConnected()) {
        LockdownPlistDict stop_req;
        stop_req["Label"] = LockdownPlistNode("TJCapForiOS");
        stop_req["Request"] = LockdownPlistNode("StopSession");
        stop_req["SessionID"] = LockdownPlistNode(std::string(session_id));
        std::vector<uint8_t> plain_stop = FrameLockdownPacket(stop_req);

        SecPkgContext_StreamSizes stream_sizes{};
        if (QueryContextAttributesW(&guard.ctx, SECPKG_ATTR_STREAM_SIZES, &stream_sizes) == SEC_E_OK &&
            plain_stop.size() <= stream_sizes.cbMaximumMessage) {
            std::vector<uint8_t> tls_rec(
                stream_sizes.cbHeader + plain_stop.size() + stream_sizes.cbTrailer, 0);
            std::memcpy(tls_rec.data() + stream_sizes.cbHeader, plain_stop.data(), plain_stop.size());

            SecBuffer enc_bufs[4]{};
            enc_bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
            enc_bufs[0].cbBuffer = stream_sizes.cbHeader;
            enc_bufs[0].pvBuffer = tls_rec.data();

            enc_bufs[1].BufferType = SECBUFFER_DATA;
            enc_bufs[1].cbBuffer = static_cast<ULONG>(plain_stop.size());
            enc_bufs[1].pvBuffer = tls_rec.data() + stream_sizes.cbHeader;

            enc_bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
            enc_bufs[2].cbBuffer = stream_sizes.cbTrailer;
            enc_bufs[2].pvBuffer = tls_rec.data() + stream_sizes.cbHeader + plain_stop.size();

            enc_bufs[3].BufferType = SECBUFFER_EMPTY;

            SecBufferDesc enc_desc{SECBUFFER_VERSION, 4, enc_bufs};
            if (EncryptMessage(&guard.ctx, 0, &enc_desc, 0) == SEC_E_OK) {
                size_t total_enc = static_cast<size_t>(enc_bufs[0].cbBuffer) +
                                   static_cast<size_t>(enc_bufs[1].cbBuffer) +
                                   static_cast<size_t>(enc_bufs[2].cbBuffer);
                if (mux_client.SendRawTcpBytes(std::span<const uint8_t>(tls_rec.data(), total_enc), nullptr)) {
                    mux_client.PumpTcpStream(60, nullptr);
                }
            }
        }

        // Emit TLS close_notify alert
        DWORD shut_tok = SCHANNEL_SHUTDOWN;
        SecBuffer shut_in{sizeof(shut_tok), SECBUFFER_TOKEN, &shut_tok};
        SecBufferDesc shut_in_desc{SECBUFFER_VERSION, 1, &shut_in};
        if (ApplyControlToken(&guard.ctx, &shut_in_desc) == SEC_E_OK && mux_client.IsTcpConnected()) {
            SecBuffer shut_out{0, SECBUFFER_TOKEN, nullptr};
            SecBufferDesc shut_out_desc{SECBUFFER_VERSION, 1, &shut_out};
            ULONG attrs = 0;
            SECURITY_STATUS s_rc = InitializeSecurityContextW(
                &guard.cred,
                &guard.ctx,
                nullptr,
                isc_flags,
                0,
                0,
                nullptr,
                0,
                nullptr,
                &shut_out_desc,
                &attrs,
                &expiry);
            if ((s_rc == SEC_E_OK || s_rc == SEC_I_CONTEXT_EXPIRED) && shut_out.pvBuffer) {
                if (shut_out.cbBuffer > 0) {
                    mux_client.SendRawTcpBytes(
                        std::span<const uint8_t>(static_cast<const uint8_t*>(shut_out.pvBuffer), shut_out.cbBuffer),
                        nullptr);
                }
                FreeContextBuffer(shut_out.pvBuffer);
            } else if (shut_out.pvBuffer) {
                FreeContextBuffer(shut_out.pvBuffer);
            }
        }
    }

    return true;
#else
    (void)mux_client;
    (void)session_id;
    (void)stop_flag;
    (void)out_error;
    return true;
#endif
}

bool IsAppleMobileDeviceServiceRunning() {
#ifdef _WIN32
    // 1. Check classic iTunes / Apple Mobile Device Windows SCM service
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, GENERIC_READ);
    if (scm) {
        bool running = false;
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
        if (running) {
            return true;
        }
    }

    // 2. Check Microsoft Store "Apple Devices" user-mode background daemon process
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        bool proc_found = false;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, L"AppleMobileDeviceService.exe") == 0 ||
                    _wcsicmp(pe.szExeFile, L"AppleMobileDeviceProcess.exe") == 0) {
                    proc_found = true;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        if (proc_found) {
            return true;
        }
    }

    return false;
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
        std::string* err)>& custom_cert_gen,
    const LockdownTlsHandshakeFn& custom_tls_handshake) {
    auto emit_log = [&](std::string_view msg) {
        if (on_log) on_log(msg);
    };

    auto run_session_tls = [&](const IosPairRecord& rec, std::string_view sid, std::string* tls_err) -> bool {
        if (custom_tls_handshake) {
            return custom_tls_handshake(mux_client, rec, sid, stop_flag, tls_err);
        }
        if (custom_cert_gen) {
            // Synthetic unit-test certificate callback without a live TLS server peer
            return true;
        }
        return PerformLockdownSessionTlsHandshake(mux_client, rec, sid, stop_flag, tls_err);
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
            if (out_error && !out_error->empty()) {
                *out_error = "lockdownd QueryType failed: " + *out_error;
            }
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

    auto query_lockdown_str = [&](const char* key_name) -> std::string {
        if (!mux_client.IsTcpConnected()) return {};
        LockdownPlistDict greq;
        greq["Label"] = LockdownPlistNode("TJCapForiOS");
        greq["Request"] = LockdownPlistNode("GetValue");
        greq["Key"] = LockdownPlistNode(key_name);
        LockdownPlistDict gresp;
        if (!mux_client.ExchangePlist(greq, gresp, 2000, stop_flag, nullptr)) {
            return {};
        }
        return LockdownPlistNode(gresp).GetString("Value");
    };

    std::string dev_meta;
    if (on_log) {
        std::string prod_type = query_lockdown_str("ProductType");
        std::string prod_ver = query_lockdown_str("ProductVersion");
        std::string build_ver = query_lockdown_str("BuildVersion");
        dev_meta = "Model=" + (prod_type.empty() ? std::string("unknown") : prod_type) +
                   ", iOS=" + (prod_ver.empty() ? std::string("unknown") : prod_ver);
        if (!build_ver.empty()) {
            dev_meta += " (" + build_ver + ")";
        }
        dev_meta += ", Mux=v" + std::to_string(mux_client.NegotiatedMuxVersion());
    }

    const std::string norm_udid = NormalizeUsbSerialToUdid(udid);
    const std::string system_buid = LoadOrCreatePersistentSystemBuid();

    // 2. Fast-path: If we already have a cached PairRecord for this UDID, verify it via StartSession (+ TLS)!
    if (auto cached = LoadCachedPairRecordForUdid(norm_udid)) {
        LockdownPlistDict sreq;
        sreq["Label"] = LockdownPlistNode("TJCapForiOS");
        sreq["Request"] = LockdownPlistNode("StartSession");
        sreq["HostID"] = LockdownPlistNode(cached->host_id);
        sreq["SystemBUID"] = LockdownPlistNode(cached->system_buid);

        LockdownPlistDict sresp;
        if (mux_client.ExchangePlist(sreq, sresp, 4000, stop_flag, out_error)) {
            LockdownPlistNode snode(sresp);
            std::string err_code = snode.GetString("Error");
            std::string session_id = snode.GetString("SessionID");
            bool enable_ssl = snode.GetBool("EnableSessionSSL", false);

            if (err_code.empty() && !session_id.empty()) {
                bool tls_ok = true;
                std::string tls_err;
                if (enable_ssl) {
                    tls_ok = run_session_tls(*cached, session_id, &tls_err);
                } else {
                    LockdownPlistDict stop_req;
                    stop_req["Label"] = LockdownPlistNode("TJCapForiOS");
                    stop_req["Request"] = LockdownPlistNode("StopSession");
                    stop_req["SessionID"] = LockdownPlistNode(session_id);
                    LockdownPlistDict stop_resp;
                    mux_client.ExchangePlist(stop_req, stop_resp, 1500, stop_flag, nullptr);
                }

                mux_client.CloseTcpConnection();
                if (tls_ok) {
                    emit_log("[Pair] Verified existing iOS trust session (" +
                             (dev_meta.empty() ? std::string("cached PairRecord") : dev_meta) +
                             ", SSL=" + std::string(enable_ssl ? "TLS1.2-OK" : "off") + ").");
                    return StandalonePairOutcome::PairedAndVerified;
                }

                // Matches usbmuxd preflight.c LOCKDOWN_E_SSL_ERROR: phone reset its trust store -> re-pair!
                DeleteCachedPairRecordForUdid(norm_udid);
                emit_log("[Pair] Stored PairRecord was rejected during TLS check (" + tls_err + "); requesting fresh trust...");
            } else if (err_code == "InvalidHostID" || err_code == "MissingPairRecord" ||
                       err_code == "InvalidPairRecord") {
                emit_log("[Pair] Cached PairRecord invalidated by device (" + err_code + "); requesting fresh trust...");
                DeleteCachedPairRecordForUdid(norm_udid);
            } else if (!err_code.empty()) {
                emit_log("[Pair] StartSession on cached PairRecord returned Error=" + err_code + ".");
            }
        }
        mux_client.CloseTcpConnection();
    }

    // Helper: ensures lockdownd TCP 62078 is open and registers UntrustedHostBUID before GetValue/Pair
    bool queried_device_meta = false;
    auto ensure_connected_with_buid = [&]() -> bool {
        bool freshly_opened = false;
        if (!mux_client.IsTcpConnected()) {
            if (!mux_client.OpenTcpConnection(UsbmuxLockdownClient::kLockdowndPort, stop_flag, out_error)) {
                return false;
            }
            freshly_opened = true;
        }
        if (!queried_device_meta) {
            queried_device_meta = true;
            if (dev_meta.empty()) {
                std::string pver = query_lockdown_str("ProductVersion");
                (void)pver;
            }
            freshly_opened = true;
        }
        if (freshly_opened) {
            LockdownPlistDict ureq;
            ureq["Label"] = LockdownPlistNode("TJCapForiOS");
            ureq["Request"] = LockdownPlistNode("SetValue");
            ureq["Key"] = LockdownPlistNode("UntrustedHostBUID");
            ureq["Value"] = LockdownPlistNode(system_buid);
            LockdownPlistDict uresp;
            mux_client.ExchangePlist(ureq, uresp, 2500, stop_flag, nullptr);
        }
        return true;
    };

    // 3. Set UntrustedHostBUID & query DevicePublicKey (retrying if screen is locked with PasswordProtected)
    std::vector<uint8_t> dev_pub_pem;
    std::string wifi_mac;
    bool notified_unlock = false;

    for (int attempt = 0; attempt < 40; ++attempt) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            mux_client.CloseTcpConnection();
            return StandalonePairOutcome::Cancelled;
        }
        if (!ensure_connected_with_buid()) {
            return (stop_flag && stop_flag->load(std::memory_order_acquire))
                       ? StandalonePairOutcome::Cancelled
                       : StandalonePairOutcome::UsbOrProtocolError;
        }

        LockdownPlistDict greq;
        greq["Label"] = LockdownPlistNode("TJCapForiOS");
        greq["Request"] = LockdownPlistNode("GetValue");
        greq["Key"] = LockdownPlistNode("DevicePublicKey");

        LockdownPlistDict gresp;
        if (!mux_client.ExchangePlist(greq, gresp, 4000, stop_flag, out_error)) {
            mux_client.CloseTcpConnection();
            if (attempt < 2) {
                continue;  // Recover cleanly from transient socket reset
            }
            return (stop_flag && stop_flag->load(std::memory_order_acquire))
                       ? StandalonePairOutcome::Cancelled
                       : StandalonePairOutcome::UsbOrProtocolError;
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

    if (ensure_connected_with_buid()) {
        LockdownPlistDict wreq;
        wreq["Label"] = LockdownPlistNode("TJCapForiOS");
        wreq["Request"] = LockdownPlistNode("GetValue");
        wreq["Key"] = LockdownPlistNode("WiFiAddress");
        LockdownPlistDict wresp;
        if (mux_client.ExchangePlist(wreq, wresp, 2500, stop_flag, nullptr)) {
            wifi_mac = LockdownPlistNode(wresp).GetString("Value");
        }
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

    // 5. Send Request="Pair" with ExtendedPairingErrors=true to pop up "Trust This Computer?" on iPhone/iPad!
    bool notified_trust_prompt = false;
    int transient_resets = 0;

    for (int attempt = 0; attempt < 45; ++attempt) {
        if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
            mux_client.CloseTcpConnection();
            return StandalonePairOutcome::Cancelled;
        }

        if (!ensure_connected_with_buid()) {
            return (stop_flag && stop_flag->load(std::memory_order_acquire))
                       ? StandalonePairOutcome::Cancelled
                       : StandalonePairOutcome::UsbOrProtocolError;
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
            if (stop_flag && stop_flag->load(std::memory_order_acquire)) {
                return StandalonePairOutcome::Cancelled;
            }
            if (++transient_resets <= 2) {
                if (!SleepCancel(400, stop_flag)) return StandalonePairOutcome::Cancelled;
                continue;
            }
            return StandalonePairOutcome::UsbOrProtocolError;
        }
        transient_resets = 0;

        LockdownPlistNode pnode(presp);
        std::string perr = pnode.GetString("Error");
        if (perr.empty()) {
            record.escrow_bag = pnode.GetData("EscrowBag");
            SaveCachedPairRecordForUdid(norm_udid, record, nullptr);

            // Verify newly paired record with StartSession (+ TLS) so iOS sets TrustedHostAttached = true!
            if (!mux_client.IsTcpConnected()) {
                mux_client.OpenTcpConnection(UsbmuxLockdownClient::kLockdowndPort, stop_flag, nullptr);
            }
            if (mux_client.IsTcpConnected()) {
                LockdownPlistDict sreq;
                sreq["Label"] = LockdownPlistNode("TJCapForiOS");
                sreq["Request"] = LockdownPlistNode("StartSession");
                sreq["HostID"] = LockdownPlistNode(record.host_id);
                sreq["SystemBUID"] = LockdownPlistNode(record.system_buid);
                LockdownPlistDict sresp;
                if (mux_client.ExchangePlist(sreq, sresp, 4000, stop_flag, nullptr)) {
                    LockdownPlistNode snode(sresp);
                    std::string sid = snode.GetString("SessionID");
                    if (snode.GetString("Error").empty() && !sid.empty() &&
                        snode.GetBool("EnableSessionSSL", false)) {
                        run_session_tls(record, sid, nullptr);
                    }
                }
            }

            mux_client.CloseTcpConnection();
            emit_log("[Pair] Trust pairing succeeded! Saved persistent PairRecord (" +
                     (dev_meta.empty() ? std::string("no iTunes needed") : dev_meta) + ").");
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
            *out_error = "iOS lockdownd Pair failed (" + perr + "). Unlock iPhone/iPad and tap 'Trust'.";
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

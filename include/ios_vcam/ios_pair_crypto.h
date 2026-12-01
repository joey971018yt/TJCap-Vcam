#pragma once

#include "ios_vcam/ios_lockdown_plist.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ios_vcam {

struct RsaPublicKeyComponents {
    std::vector<uint8_t> modulus;   // Big-endian unsigned integer bytes (leading zeros stripped)
    std::vector<uint8_t> exponent;  // Big-endian unsigned integer bytes (usually 0x01 0x00 0x01 = 65537)
};

struct IosPairRecord {
    std::string host_id;
    std::string system_buid;
    std::vector<uint8_t> root_certificate_pem;
    std::vector<uint8_t> root_private_key_pem;
    std::vector<uint8_t> host_certificate_pem;
    std::vector<uint8_t> host_private_key_pem;
    std::vector<uint8_t> device_certificate_pem;
    std::vector<uint8_t> escrow_bag;
    std::string wifi_mac_address;

    bool IsValidForSession() const {
        return !host_id.empty() && !system_buid.empty() &&
               !host_certificate_pem.empty() && !device_certificate_pem.empty() &&
               !root_certificate_pem.empty();
    }

    bool HasHostPrivateKey() const {
        return !host_private_key_pem.empty();
    }

    // Builds the public-only dictionary sent inside lockdownd Request="Pair" -> PairRecord
    LockdownPlistDict ToRequestPlistDict() const;

    // Builds the full persisted dictionary stored on disk (<UDID>.plist)
    LockdownPlistDict ToStoragePlistDict() const;

    static std::optional<IosPairRecord> FromPlistDict(const LockdownPlistDict& dict);
};

// Pure ASN.1 / PEM helpers (cross-platform & unit-testable on Linux and Windows)
bool ParseRsaPublicKeyFromPem(
    std::span<const uint8_t> pem_bytes,
    RsaPublicKeyComponents& out_pub,
    std::string* out_error = nullptr);

std::vector<uint8_t> EncodePkcs1RsaPublicKeyDer(const RsaPublicKeyComponents& pub);
std::vector<uint8_t> WrapDerAsPem(std::span<const uint8_t> der, std::string_view label);

// Normalizes 24-hex-character modern iOS USB serial descriptors (e.g. "00008110001A2B3C4D5E6F70")
// into standard Apple UDID format ("00008110-001A2B3C4D5E6F70"), matching usbmuxd usb.c.
std::string NormalizeUsbSerialToUdid(std::string_view raw_serial);

// Builds a signed X.509v3 DER certificate using a caller-supplied SHA-256 PKCS#1 v1.5 signing callback.
using RsaSha256SignCallback = std::function<bool(std::span<const uint8_t> tbs_der, std::vector<uint8_t>& out_sig)>;

bool BuildSignedIosX509CertificateDer(
    const RsaPublicKeyComponents& subject_pub,
    bool is_ca,
    bool include_key_usage,
    bool include_subject_key_id,
    std::span<const uint8_t> subject_key_id_sha1,
    const RsaSha256SignCallback& sign_tbs_sha256,
    std::vector<uint8_t>& out_cert_der,
    std::string* out_error = nullptr);

// Generates a complete Root CA + Host + Device X.509v3 PairRecord for an iOS device's public key.
// Uses Windows native CNG (BCrypt) on Windows (zero external DLLs).
bool GenerateIosPairRecordForDevice(
    std::span<const uint8_t> device_public_key_pem,
    std::string_view system_buid,
    std::string_view host_id,
    IosPairRecord& out_record,
    std::string* out_error = nullptr);

// Persistent pairing directory & HostID / SystemBUID management:
// - Stores TJCap's own pairing records in %LOCALAPPDATA%\TJCapForiOS\Pairing
// - Read-only fallback checks %ALLUSERSPROFILE%\Apple\Lockdown\<UDID>.plist if present so existing
//   trust records on the PC can be reused without re-prompting the user!
std::filesystem::path GetStandalonePairingDir();
std::string LoadOrCreatePersistentSystemBuid();
std::string DeriveDefaultHostIdFromBuid(std::string_view system_buid);

std::optional<IosPairRecord> LoadCachedPairRecordForUdid(std::string_view udid);
bool SaveCachedPairRecordForUdid(std::string_view udid, const IosPairRecord& record, std::string* out_error = nullptr);
void DeleteCachedPairRecordForUdid(std::string_view udid);

}  // namespace ios_vcam

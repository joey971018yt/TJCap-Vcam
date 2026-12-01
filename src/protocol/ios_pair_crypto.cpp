#include "ios_vcam/ios_pair_crypto.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <shlobj.h>
#endif

namespace ios_vcam {

namespace {

// Portable SHA-1 solely for RFC 5280 X.509 SubjectKeyIdentifier (160-bit hash of SubjectPublicKey BIT STRING)
std::array<uint8_t, 20> ComputeSha1(std::span<const uint8_t> data) {
    uint32_t h0 = 0x67452301U;
    uint32_t h1 = 0xEFCDAB89U;
    uint32_t h2 = 0x98BADCFEU;
    uint32_t h3 = 0x10325476U;
    uint32_t h4 = 0xC3D2E1F0U;

    std::vector<uint8_t> msg(data.begin(), data.end());
    uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80U);
    while ((msg.size() % 64U) != 56U) {
        msg.push_back(0x00U);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFU));
    }

    auto rol32 = [](uint32_t v, int s) -> uint32_t {
        return (v << s) | (v >> (32 - s));
    };

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64U) {
        uint32_t w[80] = {0};
        for (int i = 0; i < 16; ++i) {
            size_t off = chunk + static_cast<size_t>(i) * 4U;
            w[i] = (static_cast<uint32_t>(msg[off]) << 24) |
                   (static_cast<uint32_t>(msg[off + 1]) << 16) |
                   (static_cast<uint32_t>(msg[off + 2]) << 8) |
                   static_cast<uint32_t>(msg[off + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            uint32_t temp = rol32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol32(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<uint8_t, 20> digest{};
    uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        digest[i * 4 + 0] = static_cast<uint8_t>((hs[i] >> 24) & 0xFFU);
        digest[i * 4 + 1] = static_cast<uint8_t>((hs[i] >> 16) & 0xFFU);
        digest[i * 4 + 2] = static_cast<uint8_t>((hs[i] >> 8) & 0xFFU);
        digest[i * 4 + 3] = static_cast<uint8_t>(hs[i] & 0xFFU);
    }
    return digest;
}

// --- Minimal DER Encoding Builders ---

void AppendDerLength(std::vector<uint8_t>& out, size_t len) {
    if (len < 128U) {
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xFFU) {
        out.push_back(0x81U);
        out.push_back(static_cast<uint8_t>(len));
    } else if (len <= 0xFFFFU) {
        out.push_back(0x82U);
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFU));
        out.push_back(static_cast<uint8_t>(len & 0xFFU));
    } else {
        out.push_back(0x83U);
        out.push_back(static_cast<uint8_t>((len >> 16) & 0xFFU));
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFU));
        out.push_back(static_cast<uint8_t>(len & 0xFFU));
    }
}

std::vector<uint8_t> MakeDerTlv(uint8_t tag, std::span<const uint8_t> content) {
    std::vector<uint8_t> out;
    out.reserve(1 + 4 + content.size());
    out.push_back(tag);
    AppendDerLength(out, content.size());
    out.insert(out.end(), content.begin(), content.end());
    return out;
}

std::vector<uint8_t> MakeDerSequence(std::span<const uint8_t> body) {
    return MakeDerTlv(0x30U, body);
}

std::vector<uint8_t> MakeDerOctetString(std::span<const uint8_t> bytes) {
    return MakeDerTlv(0x04U, bytes);
}

std::vector<uint8_t> MakeDerBitString(std::span<const uint8_t> bytes, uint8_t unused_bits = 0) {
    std::vector<uint8_t> body;
    body.reserve(1 + bytes.size());
    body.push_back(unused_bits);
    body.insert(body.end(), bytes.begin(), bytes.end());
    return MakeDerTlv(0x03U, body);
}

std::vector<uint8_t> MakeDerUnsignedInteger(std::span<const uint8_t> be_unsigned) {
    size_t first = 0;
    while (first + 1 < be_unsigned.size() && be_unsigned[first] == 0x00U) {
        ++first;
    }
    std::vector<uint8_t> body;
    if (be_unsigned.empty()) {
        body.push_back(0x00U);
    } else {
        if ((be_unsigned[first] & 0x80U) != 0) {
            body.push_back(0x00U);
        }
        body.insert(body.end(), be_unsigned.begin() + static_cast<ptrdiff_t>(first), be_unsigned.end());
    }
    return MakeDerTlv(0x02U, body);
}

std::vector<uint8_t> MakeDerSmallInt(uint32_t v) {
    uint8_t b[4] = {
        static_cast<uint8_t>((v >> 24) & 0xFFU),
        static_cast<uint8_t>((v >> 16) & 0xFFU),
        static_cast<uint8_t>((v >> 8) & 0xFFU),
        static_cast<uint8_t>(v & 0xFFU),
    };
    return MakeDerUnsignedInteger(b);
}

void AppendVec(std::vector<uint8_t>& dst, const std::vector<uint8_t>& src) {
    dst.insert(dst.end(), src.begin(), src.end());
}

std::vector<uint8_t> MakeDerTime(std::time_t t) {
    std::tm gmt{};
#ifdef _WIN32
    gmtime_s(&gmt, &t);
#else
    gmtime_r(&t, &gmt);
#endif
    int year = gmt.tm_year + 1900;
    char buf[32] = {0};
    if (year >= 1950 && year <= 2049) {
        std::snprintf(
            buf,
            sizeof(buf),
            "%02d%02d%02d%02d%02d%02dZ",
            year % 100,
            gmt.tm_mon + 1,
            gmt.tm_mday,
            gmt.tm_hour,
            gmt.tm_min,
            gmt.tm_sec);
        std::span<const uint8_t> sp(reinterpret_cast<const uint8_t*>(buf), std::strlen(buf));
        return MakeDerTlv(0x17U, sp);  // UTCTime
    }
    std::snprintf(
        buf,
        sizeof(buf),
        "%04d%02d%02d%02d%02d%02dZ",
        year,
        gmt.tm_mon + 1,
        gmt.tm_mday,
        gmt.tm_hour,
        gmt.tm_min,
        gmt.tm_sec);
    std::span<const uint8_t> sp(reinterpret_cast<const uint8_t*>(buf), std::strlen(buf));
    return MakeDerTlv(0x18U, sp);  // GeneralizedTime
}

// OIDs
// rsaEncryption: 1.2.840.113549.1.1.1 -> 06 09 2A 86 48 86 F7 0D 01 01 01, NULL -> 05 00
std::vector<uint8_t> MakeAlgIdRsaEncryption() {
    const uint8_t kBody[] = {
        0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01,
        0x05, 0x00,
    };
    return MakeDerSequence(kBody);
}

// sha256WithRSAEncryption: 1.2.840.113549.1.1.11 -> 06 09 2A 86 48 86 F7 0D 01 01 0B, NULL -> 05 00
std::vector<uint8_t> MakeAlgIdSha256WithRsa() {
    const uint8_t kBody[] = {
        0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x0B,
        0x05, 0x00,
    };
    return MakeDerSequence(kBody);
}

std::vector<uint8_t> MakeX509Extension(
    std::span<const uint8_t> oid_bytes,
    bool critical,
    std::span<const uint8_t> extn_value_der) {
    std::vector<uint8_t> seq;
    AppendVec(seq, MakeDerTlv(0x06U, oid_bytes));
    if (critical) {
        const uint8_t kTrue[1] = {0xFFU};
        AppendVec(seq, MakeDerTlv(0x01U, kTrue));
    }
    AppendVec(seq, MakeDerOctetString(extn_value_der));
    return MakeDerSequence(seq);
}

// --- Minimal DER Reader ---

bool ReadDerTlv(
    std::span<const uint8_t> src,
    size_t& pos,
    uint8_t& out_tag,
    std::span<const uint8_t>& out_val) {
    if (pos >= src.size()) return false;
    out_tag = src[pos++];
    if (pos >= src.size()) return false;
    uint8_t len_b = src[pos++];
    size_t len = 0;
    if ((len_b & 0x80U) == 0) {
        len = len_b;
    } else {
        size_t num_oct = len_b & 0x7FU;
        if (num_oct == 0 || num_oct > 4 || pos + num_oct > src.size()) return false;
        for (size_t i = 0; i < num_oct; ++i) {
            len = (len << 8) | src[pos++];
        }
    }
    if (pos + len > src.size()) return false;
    out_val = src.subspan(pos, len);
    pos += len;
    return true;
}

std::vector<uint8_t> StripLeadingDerZeros(std::span<const uint8_t> raw) {
    size_t i = 0;
    while (i + 1 < raw.size() && raw[i] == 0x00U) {
        ++i;
    }
    return std::vector<uint8_t>(raw.begin() + static_cast<ptrdiff_t>(i), raw.end());
}

bool ParsePkcs1RsaPublicKeyDer(std::span<const uint8_t> der, RsaPublicKeyComponents& out_pub) {
    size_t pos = 0;
    uint8_t tag = 0;
    std::span<const uint8_t> seq;
    if (!ReadDerTlv(der, pos, tag, seq) || tag != 0x30U) return false;

    size_t spos = 0;
    std::span<const uint8_t> n_bytes, e_bytes;
    uint8_t t1 = 0, t2 = 0;
    if (!ReadDerTlv(seq, spos, t1, n_bytes) || t1 != 0x02U) return false;
    if (!ReadDerTlv(seq, spos, t2, e_bytes) || t2 != 0x02U) return false;

    out_pub.modulus = StripLeadingDerZeros(n_bytes);
    out_pub.exponent = StripLeadingDerZeros(e_bytes);
    return !out_pub.modulus.empty() && !out_pub.exponent.empty();
}

bool ParseSpkiRsaPublicKeyDer(std::span<const uint8_t> der, RsaPublicKeyComponents& out_pub) {
    size_t pos = 0;
    uint8_t tag = 0;
    std::span<const uint8_t> seq;
    if (!ReadDerTlv(der, pos, tag, seq) || tag != 0x30U) return false;

    size_t spos = 0;
    uint8_t alg_tag = 0, bit_tag = 0;
    std::span<const uint8_t> alg_val, bit_val;
    if (!ReadDerTlv(seq, spos, alg_tag, alg_val) || alg_tag != 0x30U) return false;
    if (!ReadDerTlv(seq, spos, bit_tag, bit_val) || bit_tag != 0x03U || bit_val.size() < 2) return false;
    // Skip leading unused-bits byte of BIT STRING
    return ParsePkcs1RsaPublicKeyDer(bit_val.subspan(1), out_pub);
}

std::string GenerateRandomUuidUpper() {
    uint8_t b[16] = {0};
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        std::random_device rd;
        for (auto& byte : b) byte = static_cast<uint8_t>(rd() & 0xFFU);
    }
#else
    std::random_device rd;
    for (auto& byte : b) byte = static_cast<uint8_t>(rd() & 0xFFU);
#endif
    b[6] = static_cast<uint8_t>((b[6] & 0x0FU) | 0x40U);  // UUID v4
    b[8] = static_cast<uint8_t>((b[8] & 0x3FU) | 0x80U);  // RFC 4122 variant

    char buf[40] = {0};
    std::snprintf(
        buf,
        sizeof(buf),
        "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        b[0], b[1], b[2], b[3],
        b[4], b[5],
        b[6], b[7],
        b[8], b[9],
        b[10], b[11], b[12], b[13], b[14], b[15]);
    return std::string(buf);
}

std::string SanitizeRawUdidChars(std::string_view udid) {
    std::string clean;
    clean.reserve(udid.size());
    for (char c : udid) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '-' || c == '_') {
            clean.push_back(c);
        }
    }
    return clean;
}

}  // namespace

std::string NormalizeUsbSerialToUdid(std::string_view raw_serial) {
    std::string clean = SanitizeRawUdidChars(raw_serial);
    if (clean.size() == 24U) {
        bool all_hex = true;
        for (char c : clean) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                all_hex = false;
                break;
            }
        }
        if (all_hex) {
            return clean.substr(0, 8) + "-" + clean.substr(8);
        }
    }
    return clean;
}

namespace {

std::string SanitizeUdidFilename(std::string_view udid) {
    return NormalizeUsbSerialToUdid(udid);
}

#ifdef _WIN32
// Encodes a Windows BCrypt BCRYPT_RSAKEY_BLOB (FULLPRIVATEBLOB) into PKCS#8 PrivateKeyInfo PEM
std::vector<uint8_t> EncodeBCryptFullRsaPrivateKeyPem(const BCRYPT_RSAKEY_BLOB* blob, size_t blob_bytes) {
    if (!blob || blob->Magic != BCRYPT_RSAFULLPRIVATE_MAGIC) {
        return {};
    }
    size_t needed = sizeof(BCRYPT_RSAKEY_BLOB) +
                    blob->cbPublicExp +
                    blob->cbModulus +
                    blob->cbPrime1 +
                    blob->cbPrime2 +
                    blob->cbPrime1 +
                    blob->cbPrime2 +
                    blob->cbPrime1 +
                    blob->cbModulus;
    if (blob_bytes < needed) {
        return {};
    }

    const uint8_t* p = reinterpret_cast<const uint8_t*>(blob) + sizeof(BCRYPT_RSAKEY_BLOB);
    std::span<const uint8_t> pub_exp(p, blob->cbPublicExp); p += blob->cbPublicExp;
    std::span<const uint8_t> modulus(p, blob->cbModulus);   p += blob->cbModulus;
    std::span<const uint8_t> prime1(p, blob->cbPrime1);     p += blob->cbPrime1;
    std::span<const uint8_t> prime2(p, blob->cbPrime2);     p += blob->cbPrime2;
    std::span<const uint8_t> exp1(p, blob->cbPrime1);       p += blob->cbPrime1;
    std::span<const uint8_t> exp2(p, blob->cbPrime2);       p += blob->cbPrime2;
    std::span<const uint8_t> coeff(p, blob->cbPrime1);      p += blob->cbPrime1;
    std::span<const uint8_t> priv_exp(p, blob->cbModulus);

    // PKCS#1 RSAPrivateKey SEQUENCE { version(0), n, e, d, p, q, dp, dq, qinv }
    std::vector<uint8_t> pkcs1_body;
    AppendVec(pkcs1_body, MakeDerSmallInt(0));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(modulus));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(pub_exp));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(priv_exp));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(prime1));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(prime2));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(exp1));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(exp2));
    AppendVec(pkcs1_body, MakeDerUnsignedInteger(coeff));
    std::vector<uint8_t> pkcs1_der = MakeDerSequence(pkcs1_body);

    // PKCS#8 PrivateKeyInfo SEQUENCE { version(0), rsaEncryption AlgId, OCTET STRING(pkcs1_der) }
    std::vector<uint8_t> pkcs8_body;
    AppendVec(pkcs8_body, MakeDerSmallInt(0));
    AppendVec(pkcs8_body, MakeAlgIdRsaEncryption());
    AppendVec(pkcs8_body, MakeDerOctetString(pkcs1_der));
    std::vector<uint8_t> pkcs8_der = MakeDerSequence(pkcs8_body);

    return WrapDerAsPem(pkcs8_der, "PRIVATE KEY");
}

struct BCryptRsaKeyGuard {
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE key = nullptr;

    ~BCryptRsaKeyGuard() {
        if (key) BCryptDestroyKey(key);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    }

    bool Generate2048(RsaPublicKeyComponents& out_pub, std::vector<uint8_t>& out_priv_pem, std::string* err) {
        if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_RSA_ALGORITHM, nullptr, 0) != 0) {
            if (err) *err = "BCryptOpenAlgorithmProvider(RSA) failed";
            return false;
        }
        if (BCryptGenerateKeyPair(alg, &key, 2048, 0) != 0) {
            if (err) *err = "BCryptGenerateKeyPair(2048) failed";
            return false;
        }
        if (BCryptFinalizeKeyPair(key, 0) != 0) {
            if (err) *err = "BCryptFinalizeKeyPair failed";
            return false;
        }

        ULONG cb_blob = 0;
        if (BCryptExportKey(key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, nullptr, 0, &cb_blob, 0) != 0 || cb_blob == 0) {
            if (err) *err = "BCryptExportKey size query failed";
            return false;
        }
        std::vector<uint8_t> raw_blob(cb_blob);
        if (BCryptExportKey(key, nullptr, BCRYPT_RSAFULLPRIVATE_BLOB, raw_blob.data(), cb_blob, &cb_blob, 0) != 0) {
            if (err) *err = "BCryptExportKey(FULLPRIVATE) failed";
            return false;
        }

        const auto* hdr = reinterpret_cast<const BCRYPT_RSAKEY_BLOB*>(raw_blob.data());
        const uint8_t* p = raw_blob.data() + sizeof(BCRYPT_RSAKEY_BLOB);
        out_pub.exponent.assign(p, p + hdr->cbPublicExp);
        p += hdr->cbPublicExp;
        out_pub.modulus.assign(p, p + hdr->cbModulus);

        out_priv_pem = EncodeBCryptFullRsaPrivateKeyPem(hdr, raw_blob.size());
        return !out_priv_pem.empty();
    }

    bool SignSha256Pkcs1(std::span<const uint8_t> tbs_der, std::vector<uint8_t>& out_sig) const {
        BCRYPT_ALG_HANDLE hash_alg = nullptr;
        if (BCryptOpenAlgorithmProvider(&hash_alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
            return false;
        }
        uint8_t digest[32] = {0};
        NTSTATUS hrc = BCryptHash(
            hash_alg,
            nullptr,
            0,
            const_cast<PUCHAR>(tbs_der.data()),
            static_cast<ULONG>(tbs_der.size()),
            digest,
            sizeof(digest));
        BCryptCloseAlgorithmProvider(hash_alg, 0);
        if (hrc != 0) {
            return false;
        }

        BCRYPT_PKCS1_PADDING_INFO pad_info{};
        pad_info.pszAlgId = BCRYPT_SHA256_ALGORITHM;

        ULONG cb_sig = 0;
        if (BCryptSignHash(key, &pad_info, digest, sizeof(digest), nullptr, 0, &cb_sig, BCRYPT_PAD_PKCS1) != 0 ||
            cb_sig == 0) {
            return false;
        }
        out_sig.resize(cb_sig);
        return BCryptSignHash(
                   key,
                   &pad_info,
                   digest,
                   sizeof(digest),
                   out_sig.data(),
                   cb_sig,
                   &cb_sig,
                   BCRYPT_PAD_PKCS1) == 0;
    }
};
#endif

}  // namespace

LockdownPlistDict IosPairRecord::ToRequestPlistDict() const {
    LockdownPlistDict d;
    d["DeviceCertificate"] = LockdownPlistNode(device_certificate_pem);
    d["HostCertificate"] = LockdownPlistNode(host_certificate_pem);
    d["HostID"] = LockdownPlistNode(host_id);
    d["RootCertificate"] = LockdownPlistNode(root_certificate_pem);
    d["SystemBUID"] = LockdownPlistNode(system_buid);
    return d;
}

LockdownPlistDict IosPairRecord::ToStoragePlistDict() const {
    LockdownPlistDict d = ToRequestPlistDict();
    if (!root_private_key_pem.empty()) {
        d["RootPrivateKey"] = LockdownPlistNode(root_private_key_pem);
    }
    if (!host_private_key_pem.empty()) {
        d["HostPrivateKey"] = LockdownPlistNode(host_private_key_pem);
    }
    if (!escrow_bag.empty()) {
        d["EscrowBag"] = LockdownPlistNode(escrow_bag);
    }
    if (!wifi_mac_address.empty()) {
        d["WiFiMACAddress"] = LockdownPlistNode(wifi_mac_address);
    }
    return d;
}

std::optional<IosPairRecord> IosPairRecord::FromPlistDict(const LockdownPlistDict& dict) {
    LockdownPlistNode wrap(dict);
    IosPairRecord r;
    r.host_id = wrap.GetString("HostID");
    r.system_buid = wrap.GetString("SystemBUID");
    r.root_certificate_pem = wrap.GetData("RootCertificate");
    r.root_private_key_pem = wrap.GetData("RootPrivateKey");
    r.host_certificate_pem = wrap.GetData("HostCertificate");
    r.host_private_key_pem = wrap.GetData("HostPrivateKey");
    r.device_certificate_pem = wrap.GetData("DeviceCertificate");
    r.escrow_bag = wrap.GetData("EscrowBag");
    r.wifi_mac_address = wrap.GetString("WiFiMACAddress");
    if (!r.IsValidForSession()) {
        return std::nullopt;
    }
    return r;
}

bool ParseRsaPublicKeyFromPem(
    std::span<const uint8_t> pem_bytes,
    RsaPublicKeyComponents& out_pub,
    std::string* out_error) {
    std::string_view sv(reinterpret_cast<const char*>(pem_bytes.data()), pem_bytes.size());
    size_t begin_marker = sv.find("-----BEGIN ");
    if (begin_marker == std::string_view::npos) {
        if (out_error) *out_error = "Missing PEM BEGIN header in DevicePublicKey";
        return false;
    }
    size_t hdr_end = sv.find("-----", begin_marker + 11);
    if (hdr_end == std::string_view::npos) {
        if (out_error) *out_error = "Malformed PEM header in DevicePublicKey";
        return false;
    }
    std::string_view label = sv.substr(begin_marker + 11, hdr_end - (begin_marker + 11));
    size_t body_start = hdr_end + 5;
    size_t end_marker = sv.find("-----END ", body_start);
    if (end_marker == std::string_view::npos) {
        if (out_error) *out_error = "Missing PEM END footer in DevicePublicKey";
        return false;
    }

    auto der = Base64Decode(sv.substr(body_start, end_marker - body_start));
    if (!der || der->empty()) {
        if (out_error) *out_error = "Failed to Base64-decode DevicePublicKey PEM";
        return false;
    }

    if (label == "RSA PUBLIC KEY") {
        if (ParsePkcs1RsaPublicKeyDer(*der, out_pub)) return true;
    } else {
        if (ParseSpkiRsaPublicKeyDer(*der, out_pub) || ParsePkcs1RsaPublicKeyDer(*der, out_pub)) {
            return true;
        }
    }
    if (out_error) *out_error = "Unsupported or malformed ASN.1 RSA public key structure";
    return false;
}

std::vector<uint8_t> EncodePkcs1RsaPublicKeyDer(const RsaPublicKeyComponents& pub) {
    std::vector<uint8_t> body;
    AppendVec(body, MakeDerUnsignedInteger(pub.modulus));
    AppendVec(body, MakeDerUnsignedInteger(pub.exponent));
    return MakeDerSequence(body);
}

std::vector<uint8_t> WrapDerAsPem(std::span<const uint8_t> der, std::string_view label) {
    std::string pem = "-----BEGIN " + std::string(label) + "-----\n";
    pem += Base64Encode(der, true);
    if (pem.empty() || pem.back() != '\n') {
        pem.push_back('\n');
    }
    pem += "-----END " + std::string(label) + "-----\n";
    return std::vector<uint8_t>(pem.begin(), pem.end());
}

bool BuildSignedIosX509CertificateDer(
    const RsaPublicKeyComponents& subject_pub,
    bool is_ca,
    bool include_key_usage,
    bool include_subject_key_id,
    std::span<const uint8_t> subject_key_id_sha1,
    const RsaSha256SignCallback& sign_tbs_sha256,
    std::vector<uint8_t>& out_cert_der,
    std::string* out_error) {
    if (subject_pub.modulus.empty() || subject_pub.exponent.empty() || !sign_tbs_sha256) {
        if (out_error) *out_error = "Invalid parameters for X.509v3 certificate generation";
        return false;
    }

    // SubjectPublicKeyInfo = SEQUENCE { rsaEncryption AlgId, BIT STRING(PKCS#1 RSAPublicKey DER) }
    std::vector<uint8_t> pkcs1_pub = EncodePkcs1RsaPublicKeyDer(subject_pub);
    std::vector<uint8_t> spki_body;
    AppendVec(spki_body, MakeAlgIdRsaEncryption());
    AppendVec(spki_body, MakeDerBitString(pkcs1_pub, 0));
    std::vector<uint8_t> spki_der = MakeDerSequence(spki_body);

    std::array<uint8_t, 20> auto_ski{};
    if (include_subject_key_id && subject_key_id_sha1.empty()) {
        auto_ski = ComputeSha1(pkcs1_pub);
        subject_key_id_sha1 = auto_ski;
    }

    // TBSCertificate
    std::vector<uint8_t> tbs_body;

    // [0] EXPLICIT Version v3 (integer 2)
    std::vector<uint8_t> ver_int = MakeDerSmallInt(2);
    AppendVec(tbs_body, MakeDerTlv(0xA0U, ver_int));

    // serialNumber (integer 1 — positive RFC 5280 compliant, matches GnuTLS/libimobiledevice)
    AppendVec(tbs_body, MakeDerSmallInt(1));

    // signature AlgorithmIdentifier (sha256WithRSAEncryption)
    AppendVec(tbs_body, MakeAlgIdSha256WithRsa());

    // issuer: empty RDNSequence (SEQUENCE {}), matching libimobiledevice OpenSSL/GnuTLS X509_new()
    AppendVec(tbs_body, MakeDerSequence({}));

    // validity: [now - 5 min, now + 10 years]
    std::time_t now = std::time(nullptr);
    if (now < 1700000000) now = 1700000000;
    std::vector<uint8_t> val_body;
    AppendVec(val_body, MakeDerTime(now - 300));
    AppendVec(val_body, MakeDerTime(now + static_cast<std::time_t>(10LL * 365 * 24 * 3600)));
    AppendVec(tbs_body, MakeDerSequence(val_body));

    // subject: empty RDNSequence (SEQUENCE {})
    AppendVec(tbs_body, MakeDerSequence({}));

    // subjectPublicKeyInfo
    AppendVec(tbs_body, spki_der);

    // [3] EXPLICIT Extensions
    std::vector<uint8_t> exts_body;
    {
        // BasicConstraints (OID 2.5.29.19 -> 55 1D 13), critical = TRUE
        const uint8_t kOidBasicConstraints[] = {0x55U, 0x1DU, 0x13U};
        std::vector<uint8_t> bc_seq_body;
        if (is_ca) {
            const uint8_t kTrue[1] = {0xFFU};
            bc_seq_body = MakeDerTlv(0x01U, kTrue);
        }
        std::vector<uint8_t> bc_der = MakeDerSequence(bc_seq_body);
        AppendVec(exts_body, MakeX509Extension(kOidBasicConstraints, true, bc_der));
    }
    if (include_subject_key_id && !subject_key_id_sha1.empty()) {
        // SubjectKeyIdentifier (OID 2.5.29.14 -> 55 1D 0E), critical = FALSE
        const uint8_t kOidSki[] = {0x55U, 0x1DU, 0x0EU};
        std::vector<uint8_t> ski_der = MakeDerOctetString(subject_key_id_sha1);
        AppendVec(exts_body, MakeX509Extension(kOidSki, false, ski_der));
    }
    if (include_key_usage) {
        // KeyUsage (OID 2.5.29.15 -> 55 1D 0F), critical = TRUE
        // digitalSignature (bit 0 = 0x80) | keyEncipherment (bit 2 = 0x20) => 0xA0, unused bits = 5
        const uint8_t kOidKeyUsage[] = {0x55U, 0x1DU, 0x0FU};
        const uint8_t kUsageBits[1] = {0xA0U};
        std::vector<uint8_t> ku_der = MakeDerBitString(kUsageBits, 5);
        AppendVec(exts_body, MakeX509Extension(kOidKeyUsage, true, ku_der));
    }
    std::vector<uint8_t> exts_seq = MakeDerSequence(exts_body);
    AppendVec(tbs_body, MakeDerTlv(0xA3U, exts_seq));

    std::vector<uint8_t> tbs_der = MakeDerSequence(tbs_body);

    std::vector<uint8_t> signature;
    if (!sign_tbs_sha256(tbs_der, signature) || signature.empty()) {
        if (out_error) *out_error = "Failed to sign X.509v3 TBSCertificate with SHA-256 RSA";
        return false;
    }

    std::vector<uint8_t> cert_body;
    AppendVec(cert_body, tbs_der);
    AppendVec(cert_body, MakeAlgIdSha256WithRsa());
    AppendVec(cert_body, MakeDerBitString(signature, 0));
    out_cert_der = MakeDerSequence(cert_body);
    return true;
}

bool GenerateIosPairRecordForDevice(
    std::span<const uint8_t> device_public_key_pem,
    std::string_view system_buid,
    std::string_view host_id,
    IosPairRecord& out_record,
    std::string* out_error) {
    RsaPublicKeyComponents dev_pub;
    if (!ParseRsaPublicKeyFromPem(device_public_key_pem, dev_pub, out_error)) {
        return false;
    }

#ifdef _WIN32
    BCryptRsaKeyGuard root_key;
    RsaPublicKeyComponents root_pub;
    std::vector<uint8_t> root_priv_pem;
    if (!root_key.Generate2048(root_pub, root_priv_pem, out_error)) {
        return false;
    }

    BCryptRsaKeyGuard host_key;
    RsaPublicKeyComponents host_pub;
    std::vector<uint8_t> host_priv_pem;
    if (!host_key.Generate2048(host_pub, host_priv_pem, out_error)) {
        return false;
    }

    auto root_signer = [&root_key](std::span<const uint8_t> tbs, std::vector<uint8_t>& sig) -> bool {
        return root_key.SignSha256Pkcs1(tbs, sig);
    };

    std::vector<uint8_t> root_cert_der;
    if (!BuildSignedIosX509CertificateDer(
            root_pub, true, false, true, {}, root_signer, root_cert_der, out_error)) {
        return false;
    }

    std::vector<uint8_t> host_cert_der;
    if (!BuildSignedIosX509CertificateDer(
            host_pub, false, true, false, {}, root_signer, host_cert_der, out_error)) {
        return false;
    }

    std::vector<uint8_t> dev_cert_der;
    if (!BuildSignedIosX509CertificateDer(
            dev_pub, false, true, true, {}, root_signer, dev_cert_der, out_error)) {
        return false;
    }

    out_record = IosPairRecord{};
    out_record.system_buid = system_buid.empty() ? GenerateRandomUuidUpper() : std::string(system_buid);
    out_record.host_id = host_id.empty() ? DeriveDefaultHostIdFromBuid(out_record.system_buid) : std::string(host_id);
    out_record.root_private_key_pem = std::move(root_priv_pem);
    out_record.host_private_key_pem = std::move(host_priv_pem);
    out_record.root_certificate_pem = WrapDerAsPem(root_cert_der, "CERTIFICATE");
    out_record.host_certificate_pem = WrapDerAsPem(host_cert_der, "CERTIFICATE");
    out_record.device_certificate_pem = WrapDerAsPem(dev_cert_der, "CERTIFICATE");
    return true;
#else
    (void)system_buid;
    (void)host_id;
    (void)out_record;
    if (out_error) {
        *out_error = "Native BCrypt RSA key generation is active on Windows builds.";
    }
    return false;
#endif
}

std::filesystem::path GetStandalonePairingDir() {
#ifdef _WIN32
    PWSTR local_app = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app)) && local_app) {
        std::filesystem::path dir = std::filesystem::path(local_app) / L"TJCapForiOS" / L"Pairing";
        CoTaskMemFree(local_app);
        return dir;
    }
#endif
    return std::filesystem::temp_directory_path() / "TJCapForiOS_Pairing";
}

std::string DeriveDefaultHostIdFromBuid(std::string_view system_buid) {
    if (system_buid.size() < 36) {
        return GenerateRandomUuidUpper();
    }
    // Deterministically derive a stable per-machine HostID from SystemBUID so re-pairing replaces the
    // same pairing slot on the iPhone rather than consuming extra slots!
    std::array<uint8_t, 20> h = ComputeSha1(
        std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(system_buid.data()), system_buid.size()));
    h[6] = static_cast<uint8_t>((h[6] & 0x0FU) | 0x40U);
    h[8] = static_cast<uint8_t>((h[8] & 0x3FU) | 0x80U);
    char buf[40] = {0};
    std::snprintf(
        buf,
        sizeof(buf),
        "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        h[0], h[1], h[2], h[3],
        h[4], h[5],
        h[6], h[7],
        h[8], h[9],
        h[10], h[11], h[12], h[13], h[14], h[15]);
    return std::string(buf);
}

std::string LoadOrCreatePersistentSystemBuid() {
    std::error_code ec;
    std::filesystem::path dir = GetStandalonePairingDir();
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path buid_file = dir / "system_buid.txt";

    if (std::filesystem::exists(buid_file, ec)) {
        std::ifstream ifs(buid_file);
        std::string existing;
        std::getline(ifs, existing);
        while (!existing.empty() && std::isspace(static_cast<unsigned char>(existing.back()))) {
            existing.pop_back();
        }
        if (existing.size() >= 32) {
            return existing;
        }
    }

#ifdef _WIN32
    // Read-only check: if Apple's SystemConfiguration.plist already exists on this PC, reuse its SystemBUID
    // so any existing %ALLUSERSPROFILE%\Apple\Lockdown\<UDID>.plist records match seamlessly!
    PWSTR prog_data = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &prog_data)) && prog_data) {
        std::filesystem::path apple_cfg =
            std::filesystem::path(prog_data) / L"Apple" / L"Lockdown" / L"SystemConfiguration.plist";
        CoTaskMemFree(prog_data);
        if (std::filesystem::exists(apple_cfg, ec)) {
            std::ifstream afs(apple_cfg, std::ios::binary);
            std::string xml((std::istreambuf_iterator<char>(afs)), std::istreambuf_iterator<char>());
            auto dict = ParseLockdownXmlPlist(xml);
            if (dict) {
                LockdownPlistNode node(*dict);
                std::string apple_buid = node.GetString("SystemBUID");
                if (apple_buid.size() >= 32) {
                    std::ofstream ofs(buid_file, std::ios::trunc);
                    ofs << apple_buid << "\n";
                    return apple_buid;
                }
            }
        }
    }
#endif

    std::string generated = GenerateRandomUuidUpper();
    std::ofstream ofs(buid_file, std::ios::trunc);
    if (ofs) {
        ofs << generated << "\n";
    }
    return generated;
}

std::optional<IosPairRecord> LoadCachedPairRecordForUdid(std::string_view udid) {
    std::string clean_udid = SanitizeUdidFilename(udid);
    std::string raw_clean = SanitizeRawUdidChars(udid);
    if (clean_udid.empty()) return std::nullopt;

    auto try_load_file = [](const std::filesystem::path& p) -> std::optional<IosPairRecord> {
        std::error_code ec;
        if (!std::filesystem::exists(p, ec)) return std::nullopt;
        std::ifstream ifs(p, std::ios::binary);
        if (!ifs) return std::nullopt;
        std::string xml((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        auto dict = ParseLockdownXmlPlist(xml);
        if (!dict) return std::nullopt;
        auto rec = IosPairRecord::FromPlistDict(*dict);
        if (rec && !rec->HasHostPrivateKey()) {
            return std::nullopt;
        }
        return rec;
    };

    // 1. Check TJCap's own user-scoped pairing store first
    std::filesystem::path standalone_dir = GetStandalonePairingDir();
    if (auto rec = try_load_file(standalone_dir / (clean_udid + ".plist"))) {
        return rec;
    }
    if (!raw_clean.empty() && raw_clean != clean_udid) {
        if (auto rec = try_load_file(standalone_dir / (raw_clean + ".plist"))) {
            return rec;
        }
    }

#ifdef _WIN32
    // 2. Read-only fallback: check %ALLUSERSPROFILE%\Apple\Lockdown\<UDID>.plist if the user ever paired earlier
    PWSTR prog_data = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &prog_data)) && prog_data) {
        std::filesystem::path lockdown_dir = std::filesystem::path(prog_data) / L"Apple" / L"Lockdown";
        CoTaskMemFree(prog_data);
        if (auto rec = try_load_file(lockdown_dir / (clean_udid + ".plist"))) {
            return rec;
        }
        if (!raw_clean.empty() && raw_clean != clean_udid) {
            if (auto rec = try_load_file(lockdown_dir / (raw_clean + ".plist"))) {
                return rec;
            }
        }
    }
#endif

    return std::nullopt;
}

bool SaveCachedPairRecordForUdid(std::string_view udid, const IosPairRecord& record, std::string* out_error) {
    std::string clean_udid = SanitizeUdidFilename(udid);
    if (clean_udid.empty()) {
        if (out_error) *out_error = "Cannot save pair record for empty UDID";
        return false;
    }
    std::error_code ec;
    std::filesystem::path dir = GetStandalonePairingDir();
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path file_path = dir / (clean_udid + ".plist");

    std::string xml = SerializeLockdownXmlPlist(record.ToStoragePlistDict());
    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (out_error) *out_error = "Failed to write pairing record file";
        return false;
    }
    ofs.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    return ofs.good();
}

void DeleteCachedPairRecordForUdid(std::string_view udid) {
    std::string clean_udid = SanitizeUdidFilename(udid);
    std::string raw_clean = SanitizeRawUdidChars(udid);
    if (clean_udid.empty()) return;
    std::error_code ec;
    std::filesystem::path dir = GetStandalonePairingDir();
    std::filesystem::remove(dir / (clean_udid + ".plist"), ec);
    if (!raw_clean.empty() && raw_clean != clean_udid) {
        std::filesystem::remove(dir / (raw_clean + ".plist"), ec);
    }
}

}  // namespace ios_vcam

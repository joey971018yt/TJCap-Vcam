#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ios_vcam {

// Lightweight XML Property List (plist v1.0) & 4-byte Big-Endian framing codec
// tailored for Apple lockdownd communication over usbmux TCP port 62078.
struct LockdownPlistNode;
using LockdownPlistDict = std::map<std::string, LockdownPlistNode>;
using LockdownPlistArray = std::vector<LockdownPlistNode>;

struct LockdownPlistNode {
    using ValueVariant = std::variant<
        std::monostate,
        bool,
        int64_t,
        std::string,
        std::vector<uint8_t>,
        LockdownPlistDict,
        LockdownPlistArray>;

    ValueVariant value;

    LockdownPlistNode() = default;
    LockdownPlistNode(bool b) : value(b) {}
    LockdownPlistNode(int64_t i) : value(i) {}
    LockdownPlistNode(int i) : value(static_cast<int64_t>(i)) {}
    LockdownPlistNode(std::string s) : value(std::move(s)) {}
    LockdownPlistNode(const char* s) : value(std::string(s ? s : "")) {}
    LockdownPlistNode(std::vector<uint8_t> d) : value(std::move(d)) {}
    LockdownPlistNode(LockdownPlistDict dict) : value(std::move(dict)) {}
    LockdownPlistNode(LockdownPlistArray arr) : value(std::move(arr)) {}

    bool IsBool() const { return std::holds_alternative<bool>(value); }
    bool IsInt() const { return std::holds_alternative<int64_t>(value); }
    bool IsString() const { return std::holds_alternative<std::string>(value); }
    bool IsData() const { return std::holds_alternative<std::vector<uint8_t>>(value); }
    bool IsDict() const { return std::holds_alternative<LockdownPlistDict>(value); }
    bool IsArray() const { return std::holds_alternative<LockdownPlistArray>(value); }

    bool AsBool(bool fallback = false) const {
        return IsBool() ? std::get<bool>(value) : fallback;
    }
    int64_t AsInt(int64_t fallback = 0) const {
        return IsInt() ? std::get<int64_t>(value) : fallback;
    }
    const std::string& AsString() const {
        static const std::string kEmpty;
        return IsString() ? std::get<std::string>(value) : kEmpty;
    }
    const std::vector<uint8_t>& AsData() const {
        static const std::vector<uint8_t> kEmpty;
        return IsData() ? std::get<std::vector<uint8_t>>(value) : kEmpty;
    }
    const LockdownPlistDict* AsDict() const {
        return IsDict() ? &std::get<LockdownPlistDict>(value) : nullptr;
    }

    const LockdownPlistNode* Find(std::string_view key) const {
        const auto* d = AsDict();
        if (!d) return nullptr;
        auto it = d->find(std::string(key));
        return (it != d->end()) ? &it->second : nullptr;
    }

    std::string GetString(std::string_view key, std::string_view fallback = "") const {
        const auto* n = Find(key);
        return (n && n->IsString()) ? n->AsString() : std::string(fallback);
    }

    bool GetBool(std::string_view key, bool fallback = false) const {
        const auto* n = Find(key);
        return (n && n->IsBool()) ? n->AsBool() : fallback;
    }

    std::vector<uint8_t> GetData(std::string_view key) const {
        const auto* n = Find(key);
        return (n && n->IsData()) ? n->AsData() : std::vector<uint8_t>{};
    }
};

std::string Base64Encode(std::span<const uint8_t> data, bool wrap_64 = false);
std::optional<std::vector<uint8_t>> Base64Decode(std::string_view b64);

std::string SerializeLockdownXmlPlist(const LockdownPlistDict& root_dict);
std::optional<LockdownPlistDict> ParseLockdownXmlPlist(std::string_view xml, std::string* out_error = nullptr);

// Wraps serialized XML plist in 4-byte Big-Endian length header for lockdownd port 62078.
std::vector<uint8_t> FrameLockdownPacket(const LockdownPlistDict& root_dict);

// Extracts one complete 4-byte Big-Endian framed XML plist from a stream buffer (consumes bytes on success).
bool TryPopLockdownPacket(
    std::vector<uint8_t>& rx_stream,
    LockdownPlistDict& out_dict,
    std::string* out_error = nullptr);

}  // namespace ios_vcam

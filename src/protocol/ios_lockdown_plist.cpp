#include "ios_vcam/ios_lockdown_plist.h"

#ifdef TJCAP_USE_RUST_CORE

#include "ios_vcam/tjcap_core_ffi.h"

#include <cstring>

namespace ios_vcam {

namespace {

void CopyStringSink(void* ctx, const uint8_t* data_ptr, size_t data_len) {
    auto* out = static_cast<std::string*>(ctx);
    if (out && data_ptr && data_len > 0) {
        out->assign(reinterpret_cast<const char*>(data_ptr), data_len);
    }
}

void CopyBytesSink(void* ctx, const uint8_t* data_ptr, size_t data_len) {
    auto* out = static_cast<std::vector<uint8_t>*>(ctx);
    if (out && data_ptr && data_len > 0) {
        out->assign(data_ptr, data_ptr + data_len);
    }
}

TjCapRsPlistNode* BuildRsNode(const LockdownPlistNode& node) {
    if (node.IsBool()) {
        return tjcap_rs_plist_node_new_bool(node.AsBool() ? 1U : 0U);
    }
    if (node.IsInt()) {
        return tjcap_rs_plist_node_new_int(node.AsInt());
    }
    if (node.IsString()) {
        const auto& s = node.AsString();
        return tjcap_rs_plist_node_new_string(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }
    if (node.IsData()) {
        const auto& d = node.AsData();
        return tjcap_rs_plist_node_new_data(d.data(), d.size());
    }
    if (const auto* dict = node.AsDict()) {
        TjCapRsPlistNode* rs_dict = tjcap_rs_plist_node_new_dict();
        if (rs_dict) {
            for (const auto& [k, v] : *dict) {
                TjCapRsPlistNode* child = BuildRsNode(v);
                if (child) {
                    tjcap_rs_plist_dict_insert(
                        rs_dict, reinterpret_cast<const uint8_t*>(k.data()), k.size(), child);
                }
            }
        }
        return rs_dict;
    }
    if (node.IsArray()) {
        const auto& arr = std::get<LockdownPlistArray>(node.value);
        TjCapRsPlistNode* rs_arr = tjcap_rs_plist_node_new_array();
        if (rs_arr) {
            for (const auto& elem : arr) {
                TjCapRsPlistNode* child = BuildRsNode(elem);
                if (child) {
                    tjcap_rs_plist_array_push(rs_arr, child);
                }
            }
        }
        return rs_arr;
    }
    return tjcap_rs_plist_node_new_none();
}

LockdownPlistNode FromRsNode(const TjCapRsPlistNode* rs_node) {
    if (!rs_node) {
        return {};
    }
    switch (tjcap_rs_plist_node_kind(rs_node)) {
        case 1:
            return LockdownPlistNode(tjcap_rs_plist_node_as_bool(rs_node) != 0);
        case 2:
            return LockdownPlistNode(tjcap_rs_plist_node_as_int(rs_node));
        case 3: {
            const uint8_t* ptr = nullptr;
            size_t len = 0;
            tjcap_rs_plist_node_as_bytes(rs_node, &ptr, &len);
            if (ptr && len > 0) {
                return LockdownPlistNode(std::string(reinterpret_cast<const char*>(ptr), len));
            }
            return LockdownPlistNode(std::string());
        }
        case 4: {
            const uint8_t* ptr = nullptr;
            size_t len = 0;
            tjcap_rs_plist_node_as_bytes(rs_node, &ptr, &len);
            if (ptr && len > 0) {
                return LockdownPlistNode(std::vector<uint8_t>(ptr, ptr + len));
            }
            return LockdownPlistNode(std::vector<uint8_t>());
        }
        case 5: {
            LockdownPlistDict dict;
            const size_t n = tjcap_rs_plist_dict_len(rs_node);
            for (size_t i = 0; i < n; ++i) {
                const uint8_t* kptr = nullptr;
                size_t klen = 0;
                const TjCapRsPlistNode* vref = nullptr;
                if (tjcap_rs_plist_dict_entry_at(rs_node, i, &kptr, &klen, &vref) != 0) {
                    std::string key = (kptr && klen > 0)
                                          ? std::string(reinterpret_cast<const char*>(kptr), klen)
                                          : std::string();
                    dict[std::move(key)] = FromRsNode(vref);
                }
            }
            return LockdownPlistNode(std::move(dict));
        }
        case 6: {
            LockdownPlistArray arr;
            const size_t n = tjcap_rs_plist_array_len(rs_node);
            arr.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                arr.push_back(FromRsNode(tjcap_rs_plist_array_elem_at(rs_node, i)));
            }
            return LockdownPlistNode(std::move(arr));
        }
        default:
            return {};
    }
}

}  // namespace

std::string Base64Encode(std::span<const uint8_t> data, bool wrap_64) {
    std::string out;
    tjcap_rs_base64_encode(data.data(), data.size(), wrap_64 ? 1U : 0U, &out, &CopyStringSink);
    return out;
}

std::optional<std::vector<uint8_t>> Base64Decode(std::string_view b64) {
    std::vector<uint8_t> out;
    if (tjcap_rs_base64_decode(
            reinterpret_cast<const uint8_t*>(b64.data()), b64.size(), &out, &CopyBytesSink) == 0) {
        return std::nullopt;
    }
    return out;
}

std::string SerializeLockdownXmlPlist(const LockdownPlistDict& root_dict) {
    std::string out;
    TjCapRsPlistNode* rs = BuildRsNode(LockdownPlistNode(root_dict));
    if (rs) {
        tjcap_rs_plist_serialize_xml(rs, &out, &CopyStringSink);
        tjcap_rs_plist_node_free(rs);
    }
    return out;
}

std::optional<LockdownPlistDict> ParseLockdownXmlPlist(std::string_view xml, std::string* out_error) {
    uint8_t err_buf[256] = {0};
    TjCapRsPlistNode* rs = tjcap_rs_plist_parse_xml(
        reinterpret_cast<const uint8_t*>(xml.data()), xml.size(), err_buf, sizeof(err_buf));
    if (!rs) {
        if (out_error && err_buf[0] != 0) {
            *out_error = reinterpret_cast<const char*>(err_buf);
        }
        return std::nullopt;
    }
    LockdownPlistNode root = FromRsNode(rs);
    tjcap_rs_plist_node_free(rs);
    if (const auto* d = root.AsDict()) {
        return *d;
    }
    return std::nullopt;
}

std::vector<uint8_t> FrameLockdownPacket(const LockdownPlistDict& root_dict) {
    std::vector<uint8_t> out;
    TjCapRsPlistNode* rs = BuildRsNode(LockdownPlistNode(root_dict));
    if (rs) {
        tjcap_rs_plist_frame_packet(rs, &out, &CopyBytesSink);
        tjcap_rs_plist_node_free(rs);
    }
    return out;
}

bool TryPopLockdownPacket(
    std::vector<uint8_t>& rx_stream,
    LockdownPlistDict& out_dict,
    std::string* out_error) {
    size_t consumed = 0;
    uint8_t clear_all = 0;
    uint8_t err_buf[256] = {0};
    TjCapRsPlistNode* rs = tjcap_rs_plist_try_pop_packet(
        rx_stream.data(), rx_stream.size(), &consumed, &clear_all, err_buf, sizeof(err_buf));
    if (clear_all != 0) {
        rx_stream.clear();
    } else if (consumed > 0 && consumed <= rx_stream.size()) {
        rx_stream.erase(rx_stream.begin(), rx_stream.begin() + static_cast<std::ptrdiff_t>(consumed));
    }
    if (!rs) {
        if (out_error && err_buf[0] != 0) {
            *out_error = reinterpret_cast<const char*>(err_buf);
        }
        return false;
    }
    LockdownPlistNode root = FromRsNode(rs);
    tjcap_rs_plist_node_free(rs);
    if (const auto* d = root.AsDict()) {
        out_dict = *d;
        return true;
    }
    return false;
}

}  // namespace ios_vcam

#else  // !TJCAP_USE_RUST_CORE (fallback for cross-compilers without Rust std target)

#include <cctype>
#include <cstdlib>

namespace ios_vcam {

namespace {

constexpr const char kBase64Alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void AppendXmlEscaped(std::string& out, std::string_view s) {
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(c); break;
        }
    }
}

std::string UnescapeXmlEntities(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            size_t semi = s.find(';', i + 1);
            if (semi != std::string_view::npos && semi - i <= 10) {
                std::string_view ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos") { out.push_back('\''); i = semi; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    unsigned long code = 0;
                    if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                        code = std::strtoul(std::string(ent.substr(2)).c_str(), nullptr, 16);
                    } else {
                        code = std::strtoul(std::string(ent.substr(1)).c_str(), nullptr, 10);
                    }
                    if (code > 0 && code <= 0x7F) {
                        out.push_back(static_cast<char>(code));
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

void SerializeNodeXml(std::string& out, const LockdownPlistNode& node, int indent) {
    auto pad = [&](int depth) {
        for (int i = 0; i < depth; ++i) out.push_back('\t');
    };

    if (node.IsBool()) {
        pad(indent);
        out += node.AsBool() ? "<true/>\n" : "<false/>\n";
    } else if (node.IsInt()) {
        pad(indent);
        out += "<integer>" + std::to_string(node.AsInt()) + "</integer>\n";
    } else if (node.IsString()) {
        pad(indent);
        out += "<string>";
        AppendXmlEscaped(out, node.AsString());
        out += "</string>\n";
    } else if (node.IsData()) {
        pad(indent);
        out += "<data>\n";
        std::string b64 = Base64Encode(node.AsData(), true);
        size_t line_start = 0;
        while (line_start < b64.size()) {
            size_t nl = b64.find('\n', line_start);
            std::string_view line = (nl == std::string::npos)
                                        ? std::string_view(b64).substr(line_start)
                                        : std::string_view(b64).substr(line_start, nl - line_start);
            if (!line.empty()) {
                pad(indent);
                out.append(line.data(), line.size());
                out.push_back('\n');
            }
            if (nl == std::string::npos) break;
            line_start = nl + 1;
        }
        pad(indent);
        out += "</data>\n";
    } else if (const auto* dict = node.AsDict()) {
        if (dict->empty()) {
            pad(indent);
            out += "<dict/>\n";
            return;
        }
        pad(indent);
        out += "<dict>\n";
        for (const auto& [k, v] : *dict) {
            pad(indent + 1);
            out += "<key>";
            AppendXmlEscaped(out, k);
            out += "</key>\n";
            SerializeNodeXml(out, v, indent + 1);
        }
        pad(indent);
        out += "</dict>\n";
    } else if (node.IsArray()) {
        const auto& arr = std::get<LockdownPlistArray>(node.value);
        if (arr.empty()) {
            pad(indent);
            out += "<array/>\n";
            return;
        }
        pad(indent);
        out += "<array>\n";
        for (const auto& elem : arr) {
            SerializeNodeXml(out, elem, indent + 1);
        }
        pad(indent);
        out += "</array>\n";
    }
}

class XmlPlistParser {
public:
    explicit XmlPlistParser(std::string_view src) : src_(src) {}

    bool ParseRootDict(LockdownPlistDict& out, std::string* err) {
        while (SkipWhitespaceAndComments()) {
            if (StartsWith("<?") || StartsWith("<!DOCTYPE") || StartsWith("<!doctype")) {
                if (!SkipDeclarationTag(err)) return false;
                continue;
            }
            break;
        }
        if (StartsWith("<plist")) {
            size_t close = src_.find('>', pos_);
            if (close == std::string_view::npos) {
                if (err) *err = "Unclosed <plist> tag";
                return false;
            }
            pos_ = close + 1;
        }
        LockdownPlistNode root;
        if (!ParseValue(root, err)) return false;
        const auto* d = root.AsDict();
        if (!d) {
            if (err) *err = "Root plist element is not a <dict>";
            return false;
        }
        out = *d;
        return true;
    }

private:
    bool StartsWith(std::string_view prefix) const {
        return pos_ + prefix.size() <= src_.size() &&
               src_.substr(pos_, prefix.size()) == prefix;
    }

    bool SkipWhitespaceAndComments() {
        while (pos_ < src_.size()) {
            while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_]))) {
                ++pos_;
            }
            if (StartsWith("<!--")) {
                size_t end_c = src_.find("-->", pos_ + 4);
                if (end_c == std::string_view::npos) {
                    pos_ = src_.size();
                    return false;
                }
                pos_ = end_c + 3;
                continue;
            }
            break;
        }
        return pos_ < src_.size();
    }

    bool SkipDeclarationTag(std::string* err) {
        if (StartsWith("<?")) {
            size_t end_q = src_.find("?>", pos_ + 2);
            if (end_q == std::string_view::npos) {
                if (err) *err = "Unclosed XML processing instruction";
                return false;
            }
            pos_ = end_q + 2;
            return true;
        }
        int depth = 0;
        while (pos_ < src_.size()) {
            if (src_[pos_] == '<') ++depth;
            else if (src_[pos_] == '>') {
                --depth;
                if (depth <= 0) {
                    ++pos_;
                    return true;
                }
            }
            ++pos_;
        }
        if (err) *err = "Unclosed DOCTYPE declaration";
        return false;
    }

    bool ReadTag(std::string& out_name, bool& out_is_closing, bool& out_self_closing, std::string* err) {
        if (!SkipWhitespaceAndComments() || src_[pos_] != '<') {
            if (err) *err = "Expected XML opening '<'";
            return false;
        }
        ++pos_;
        out_is_closing = false;
        out_self_closing = false;
        if (pos_ < src_.size() && src_[pos_] == '/') {
            out_is_closing = true;
            ++pos_;
        }
        size_t start = pos_;
        while (pos_ < src_.size() && !std::isspace(static_cast<unsigned char>(src_[pos_])) &&
               src_[pos_] != '>' && src_[pos_] != '/') {
            ++pos_;
        }
        out_name = std::string(src_.substr(start, pos_ - start));
        while (pos_ < src_.size() && src_[pos_] != '>') {
            if (src_[pos_] == '/') out_self_closing = true;
            ++pos_;
        }
        if (pos_ >= src_.size() || src_[pos_] != '>') {
            if (err) *err = "Unclosed XML tag <" + out_name + ">";
            return false;
        }
        ++pos_;
        return !out_name.empty();
    }

    bool ReadTextUntilCloseTag(std::string_view tag_name, std::string& out_raw_text, std::string* err) {
        std::string close_pat = "</" + std::string(tag_name) + ">";
        size_t end_pos = src_.find(close_pat, pos_);
        if (end_pos == std::string_view::npos) {
            if (err) *err = "Missing closing tag " + close_pat;
            return false;
        }
        out_raw_text = std::string(src_.substr(pos_, end_pos - pos_));
        pos_ = end_pos + close_pat.size();
        return true;
    }

    bool ParseValue(LockdownPlistNode& out, std::string* err, int depth = 0) {
        if (depth > 32) {
            if (err) *err = "Plist nesting depth exceeded limit";
            return false;
        }
        std::string tag;
        bool closing = false;
        bool self_closing = false;
        if (!ReadTag(tag, closing, self_closing, err) || closing) {
            if (err && err->empty()) *err = "Unexpected closing tag </" + tag + ">";
            return false;
        }

        if (tag == "true") {
            out = LockdownPlistNode(true);
            return true;
        }
        if (tag == "false") {
            out = LockdownPlistNode(false);
            return true;
        }
        if (tag == "string" || tag == "date") {
            if (self_closing) {
                out = LockdownPlistNode(std::string{});
                return true;
            }
            std::string raw;
            if (!ReadTextUntilCloseTag(tag, raw, err)) return false;
            out = LockdownPlistNode(UnescapeXmlEntities(raw));
            return true;
        }
        if (tag == "integer" || tag == "real") {
            if (self_closing) {
                out = LockdownPlistNode(int64_t{0});
                return true;
            }
            std::string raw;
            if (!ReadTextUntilCloseTag(tag, raw, err)) return false;
            out = LockdownPlistNode(static_cast<int64_t>(std::strtoll(raw.c_str(), nullptr, 10)));
            return true;
        }
        if (tag == "data") {
            if (self_closing) {
                out = LockdownPlistNode(std::vector<uint8_t>{});
                return true;
            }
            std::string raw;
            if (!ReadTextUntilCloseTag(tag, raw, err)) return false;
            auto decoded = Base64Decode(raw);
            if (!decoded) {
                if (err) *err = "Invalid Base64 inside <data> element";
                return false;
            }
            out = LockdownPlistNode(std::move(*decoded));
            return true;
        }
        if (tag == "dict") {
            LockdownPlistDict dict;
            if (self_closing) {
                out = LockdownPlistNode(std::move(dict));
                return true;
            }
            while (true) {
                if (!SkipWhitespaceAndComments()) {
                    if (err) *err = "Unexpected EOF inside <dict>";
                    return false;
                }
                if (StartsWith("</dict>")) {
                    pos_ += 7;
                    break;
                }
                std::string ktag;
                bool kclose = false;
                bool kself = false;
                if (!ReadTag(ktag, kclose, kself, err) || kclose || ktag != "key") {
                    if (err && err->empty()) *err = "Expected <key> inside <dict>";
                    return false;
                }
                std::string key_raw;
                if (!kself && !ReadTextUntilCloseTag("key", key_raw, err)) return false;
                std::string key = UnescapeXmlEntities(key_raw);

                LockdownPlistNode val;
                if (!ParseValue(val, err, depth + 1)) return false;
                dict[std::move(key)] = std::move(val);
            }
            out = LockdownPlistNode(std::move(dict));
            return true;
        }
        if (tag == "array") {
            LockdownPlistArray arr;
            if (self_closing) {
                out = LockdownPlistNode(std::move(arr));
                return true;
            }
            while (true) {
                if (!SkipWhitespaceAndComments()) {
                    if (err) *err = "Unexpected EOF inside <array>";
                    return false;
                }
                if (StartsWith("</array>")) {
                    pos_ += 8;
                    break;
                }
                LockdownPlistNode elem;
                if (!ParseValue(elem, err, depth + 1)) return false;
                arr.push_back(std::move(elem));
            }
            out = LockdownPlistNode(std::move(arr));
            return true;
        }

        if (err) *err = "Unsupported plist tag: <" + tag + ">";
        return false;
    }

    std::string_view src_;
    size_t pos_ = 0;
};

}  // namespace

std::string Base64Encode(std::span<const uint8_t> data, bool wrap_64) {
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4 + (wrap_64 ? (data.size() / 48 + 2) : 0));
    size_t col = 0;
    auto push_ch = [&](char c) {
        out.push_back(c);
        if (wrap_64 && ++col == 64) {
            out.push_back('\n');
            col = 0;
        }
    };

    size_t i = 0;
    while (i + 3 <= data.size()) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8) |
                     static_cast<uint32_t>(data[i + 2]);
        push_ch(kBase64Alphabet[(v >> 18) & 0x3F]);
        push_ch(kBase64Alphabet[(v >> 12) & 0x3F]);
        push_ch(kBase64Alphabet[(v >> 6) & 0x3F]);
        push_ch(kBase64Alphabet[v & 0x3F]);
        i += 3;
    }
    size_t rem = data.size() - i;
    if (rem == 1) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        push_ch(kBase64Alphabet[(v >> 18) & 0x3F]);
        push_ch(kBase64Alphabet[(v >> 12) & 0x3F]);
        push_ch('=');
        push_ch('=');
    } else if (rem == 2) {
        uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                     (static_cast<uint32_t>(data[i + 1]) << 8);
        push_ch(kBase64Alphabet[(v >> 18) & 0x3F]);
        push_ch(kBase64Alphabet[(v >> 12) & 0x3F]);
        push_ch(kBase64Alphabet[(v >> 6) & 0x3F]);
        push_ch('=');
    }
    return out;
}

std::optional<std::vector<uint8_t>> Base64Decode(std::string_view b64) {
    auto decode_val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };

    std::vector<uint8_t> out;
    out.reserve((b64.size() * 3) / 4);
    uint32_t accum = 0;
    int bits = 0;
    bool seen_pad = false;

    for (char raw_c : b64) {
        unsigned char c = static_cast<unsigned char>(raw_c);
        if (std::isspace(c)) continue;
        if (c == '=') {
            seen_pad = true;
            continue;
        }
        if (seen_pad) {
            return std::nullopt;
        }
        int v = decode_val(c);
        if (v < 0) {
            return std::nullopt;
        }
        accum = (accum << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((accum >> bits) & 0xFFU));
        }
    }
    return out;
}

std::string SerializeLockdownXmlPlist(const LockdownPlistDict& root_dict) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
        "<plist version=\"1.0\">\n";
    SerializeNodeXml(xml, LockdownPlistNode(root_dict), 0);
    xml += "</plist>\n";
    return xml;
}

std::optional<LockdownPlistDict> ParseLockdownXmlPlist(std::string_view xml, std::string* out_error) {
    XmlPlistParser parser(xml);
    LockdownPlistDict out;
    if (!parser.ParseRootDict(out, out_error)) {
        return std::nullopt;
    }
    return out;
}

std::vector<uint8_t> FrameLockdownPacket(const LockdownPlistDict& root_dict) {
    std::string xml = SerializeLockdownXmlPlist(root_dict);
    uint32_t len = static_cast<uint32_t>(xml.size());
    std::vector<uint8_t> pkt(4 + xml.size());
    pkt[0] = static_cast<uint8_t>((len >> 24) & 0xFFU);
    pkt[1] = static_cast<uint8_t>((len >> 16) & 0xFFU);
    pkt[2] = static_cast<uint8_t>((len >> 8) & 0xFFU);
    pkt[3] = static_cast<uint8_t>(len & 0xFFU);
    if (!xml.empty()) {
        std::copy(xml.begin(), xml.end(), pkt.begin() + 4);
    }
    return pkt;
}

bool TryPopLockdownPacket(
    std::vector<uint8_t>& rx_stream,
    LockdownPlistDict& out_dict,
    std::string* out_error) {
    if (rx_stream.size() < 4) {
        return false;
    }
    uint32_t body_len = (static_cast<uint32_t>(rx_stream[0]) << 24) |
                        (static_cast<uint32_t>(rx_stream[1]) << 16) |
                        (static_cast<uint32_t>(rx_stream[2]) << 8) |
                        static_cast<uint32_t>(rx_stream[3]);
    if (body_len == 0 || body_len > 4 * 1024 * 1024) {
        if (out_error) {
            *out_error = "Invalid lockdownd plist frame size: " + std::to_string(body_len);
        }
        rx_stream.clear();
        return false;
    }
    if (rx_stream.size() < 4ULL + body_len) {
        return false;
    }

    std::string_view xml_view(reinterpret_cast<const char*>(rx_stream.data() + 4), body_len);
    auto parsed = ParseLockdownXmlPlist(xml_view, out_error);
    rx_stream.erase(rx_stream.begin(), rx_stream.begin() + 4 + body_len);
    if (!parsed) {
        return false;
    }
    out_dict = std::move(*parsed);
    return true;
}

}  // namespace ios_vcam

#endif  // TJCAP_USE_RUST_CORE

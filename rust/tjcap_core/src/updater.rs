//! Cross-platform SemVer parser/comparator and RFC 8259 GitHub Releases JSON parser.

use std::collections::BTreeMap;

const MAX_JSON_DEPTH: usize = 32;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct SemVer {
    pub major: i32,
    pub minor: i32,
    pub patch: i32,
    pub build: i32,
    pub is_prerelease: u8,
    pub valid: u8,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ReleaseAssetInfo {
    pub name: String,
    pub browser_download_url: String,
    pub size_bytes: u64,
    pub sha256_hex: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct GitHubReleaseInfo {
    pub tag_name: String,
    pub title: String,
    pub html_url: String,
    pub published_at: String,
    pub body_markdown: String,
    pub draft: bool,
    pub prerelease: bool,
    pub assets: Vec<ReleaseAssetInfo>,
    pub setup_exe: ReleaseAssetInfo,
    pub portable_zip: ReleaseAssetInfo,
}

pub fn parse_semver(ver_str: &str) -> SemVer {
    let mut sv = SemVer::default();
    let bytes = ver_str.as_bytes();
    let mut i = 0usize;
    while i < bytes.len() && bytes[i].is_ascii_whitespace() {
        i += 1;
    }
    if i < bytes.len() && (bytes[i] == b'v' || bytes[i] == b'V') {
        i += 1;
    }

    let mut parts = [0i32; 4];
    let mut part_idx = 0usize;
    let mut any_digit = false;

    while i < bytes.len() && part_idx < 4 {
        if !bytes[i].is_ascii_digit() {
            break;
        }
        any_digit = true;
        let mut val: i64 = 0;
        while i < bytes.len() && bytes[i].is_ascii_digit() {
            val = (val * 10 + i64::from(bytes[i] - b'0')).min(999_999);
            i += 1;
        }
        parts[part_idx] = val as i32;
        part_idx += 1;
        if i < bytes.len() && bytes[i] == b'.' {
            i += 1;
        } else {
            break;
        }
    }

    if !any_digit {
        return sv;
    }
    if i < bytes.len() && bytes[i] == b'-' {
        sv.is_prerelease = 1;
    }

    sv.major = parts[0];
    sv.minor = parts[1];
    sv.patch = parts[2];
    sv.build = parts[3];
    sv.valid = 1;
    sv
}

pub fn compare_semver(a: &SemVer, b: &SemVer) -> i32 {
    if a.major != b.major {
        return if a.major < b.major { -1 } else { 1 };
    }
    if a.minor != b.minor {
        return if a.minor < b.minor { -1 } else { 1 };
    }
    if a.patch != b.patch {
        return if a.patch < b.patch { -1 } else { 1 };
    }
    if a.build != b.build {
        return if a.build < b.build { -1 } else { 1 };
    }
    let a_pre = a.is_prerelease != 0;
    let b_pre = b.is_prerelease != 0;
    if a_pre != b_pre {
        return if a_pre { -1 } else { 1 };
    }
    0
}

pub fn is_remote_version_newer(current_version: &str, remote_tag: &str) -> bool {
    let local_v = parse_semver(current_version);
    let remote_v = parse_semver(remote_tag);
    if local_v.valid == 0 || remote_v.valid == 0 {
        return false;
    }
    compare_semver(&remote_v, &local_v) > 0
}

#[derive(Clone, Debug)]
enum JsonValue {
    Null,
    Bool(bool),
    Uint(u64),
    Float(f64),
    String(String),
    Array(Vec<JsonValue>),
    Object(BTreeMap<String, JsonValue>),
}

impl JsonValue {
    fn as_bool(&self, def: bool) -> bool {
        match self {
            JsonValue::Bool(b) => *b,
            _ => def,
        }
    }

    fn as_uint(&self, def: u64) -> u64 {
        match self {
            JsonValue::Uint(u) => *u,
            JsonValue::Float(f) if *f >= 0.0 => *f as u64,
            _ => def,
        }
    }

    fn as_str(&self) -> Option<&str> {
        match self {
            JsonValue::String(s) => Some(s.as_str()),
            _ => None,
        }
    }

    fn as_object(&self) -> Option<&BTreeMap<String, JsonValue>> {
        match self {
            JsonValue::Object(o) => Some(o),
            _ => None,
        }
    }

    fn as_array(&self) -> Option<&[JsonValue]> {
        match self {
            JsonValue::Array(a) => Some(a.as_slice()),
            _ => None,
        }
    }
}

struct MiniJsonParser<'a> {
    src: &'a [u8],
    pos: usize,
}

impl<'a> MiniJsonParser<'a> {
    fn new(src: &'a [u8]) -> Self {
        Self { src, pos: 0 }
    }

    fn skip_ws(&mut self) {
        if self.pos == 0
            && self.src.len() >= 3
            && self.src[0] == 0xEF
            && self.src[1] == 0xBB
            && self.src[2] == 0xBF
        {
            self.pos = 3;
        }
        while self.pos < self.src.len() {
            match self.src[self.pos] {
                b' ' | b'\t' | b'\r' | b'\n' => self.pos += 1,
                _ => break,
            }
        }
    }

    fn parse_hex4(&mut self) -> Option<u16> {
        if self.pos + 4 > self.src.len() {
            return None;
        }
        let mut val: u16 = 0;
        for _ in 0..4 {
            let b = self.src[self.pos];
            self.pos += 1;
            let hv: u16 = match b {
                b'0'..=b'9' => u16::from(b - b'0'),
                b'a'..=b'f' => u16::from(b - b'a' + 10),
                b'A'..=b'F' => u16::from(b - b'A' + 10),
                _ => return None,
            };
            val = (val << 4) | hv;
        }
        Some(val)
    }

    fn parse_string(&mut self) -> Option<String> {
        if self.pos >= self.src.len() || self.src[self.pos] != b'"' {
            return None;
        }
        self.pos += 1;
        let mut out = Vec::new();
        while self.pos < self.src.len() {
            let b = self.src[self.pos];
            self.pos += 1;
            if b == b'"' {
                return String::from_utf8(out).ok();
            }
            if b < 0x20 {
                return None;
            }
            if b != b'\\' {
                out.push(b);
                continue;
            }
            if self.pos >= self.src.len() {
                return None;
            }
            let esc = self.src[self.pos];
            self.pos += 1;
            match esc {
                b'"' => out.push(b'"'),
                b'\\' => out.push(b'\\'),
                b'/' => out.push(b'/'),
                b'b' => out.push(0x08),
                b'f' => out.push(0x0C),
                b'n' => out.push(b'\n'),
                b'r' => out.push(b'\r'),
                b't' => out.push(b'\t'),
                b'u' => {
                    let u1 = self.parse_hex4()?;
                    let mut cp = u32::from(u1);
                    if (0xD800..=0xDBFF).contains(&u1)
                        && self.pos + 2 <= self.src.len()
                        && self.src[self.pos] == b'\\'
                        && self.src[self.pos + 1] == b'u'
                    {
                        self.pos += 2;
                        let u2 = self.parse_hex4()?;
                        if (0xDC00..=0xDFFF).contains(&u2) {
                            cp = 0x10000
                                + ((u32::from(u1 - 0xD800) << 10) | u32::from(u2 - 0xDC00));
                        }
                    }
                    if let Some(ch) = char::from_u32(cp) {
                        let mut buf = [0u8; 4];
                        out.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                    }
                }
                _ => return None,
            }
        }
        None
    }

    fn parse_number(&mut self) -> Option<JsonValue> {
        let start = self.pos;
        let mut neg = false;
        if self.pos < self.src.len() && self.src[self.pos] == b'-' {
            neg = true;
            self.pos += 1;
        }
        if self.pos >= self.src.len() || !self.src[self.pos].is_ascii_digit() {
            return None;
        }
        let mut uval: u64 = 0;
        let mut overflow = false;
        while self.pos < self.src.len() && self.src[self.pos].is_ascii_digit() {
            let digit = u64::from(self.src[self.pos] - b'0');
            if uval > (u64::MAX - digit) / 10 {
                overflow = true;
            } else {
                uval = uval * 10 + digit;
            }
            self.pos += 1;
        }
        let mut is_float = false;
        if self.pos < self.src.len() && self.src[self.pos] == b'.' {
            is_float = true;
            self.pos += 1;
            if self.pos >= self.src.len() || !self.src[self.pos].is_ascii_digit() {
                return None;
            }
            while self.pos < self.src.len() && self.src[self.pos].is_ascii_digit() {
                self.pos += 1;
            }
        }
        if self.pos < self.src.len() && (self.src[self.pos] == b'e' || self.src[self.pos] == b'E')
        {
            is_float = true;
            self.pos += 1;
            if self.pos < self.src.len()
                && (self.src[self.pos] == b'+' || self.src[self.pos] == b'-')
            {
                self.pos += 1;
            }
            if self.pos >= self.src.len() || !self.src[self.pos].is_ascii_digit() {
                return None;
            }
            while self.pos < self.src.len() && self.src[self.pos].is_ascii_digit() {
                self.pos += 1;
            }
        }
        if !neg && !is_float && !overflow {
            return Some(JsonValue::Uint(uval));
        }
        let num_str = std::str::from_utf8(&self.src[start..self.pos]).ok()?;
        let d = num_str.parse::<f64>().ok()?;
        Some(JsonValue::Float(d))
    }

    fn parse_value(&mut self, depth: usize) -> Option<JsonValue> {
        if depth > MAX_JSON_DEPTH {
            return None;
        }
        self.skip_ws();
        let b = *self.src.get(self.pos)?;
        match b {
            b'"' => self.parse_string().map(JsonValue::String),
            b'{' => {
                self.pos += 1;
                self.skip_ws();
                let mut obj = BTreeMap::new();
                if self.pos < self.src.len() && self.src[self.pos] == b'}' {
                    self.pos += 1;
                    return Some(JsonValue::Object(obj));
                }
                while self.pos < self.src.len() {
                    self.skip_ws();
                    let key = self.parse_string()?;
                    self.skip_ws();
                    if self.pos >= self.src.len() || self.src[self.pos] != b':' {
                        return None;
                    }
                    self.pos += 1;
                    let val = self.parse_value(depth + 1)?;
                    obj.insert(key, val);
                    self.skip_ws();
                    if self.pos < self.src.len() && self.src[self.pos] == b',' {
                        self.pos += 1;
                        continue;
                    }
                    if self.pos < self.src.len() && self.src[self.pos] == b'}' {
                        self.pos += 1;
                        return Some(JsonValue::Object(obj));
                    }
                    return None;
                }
                None
            }
            b'[' => {
                self.pos += 1;
                self.skip_ws();
                let mut arr = Vec::new();
                if self.pos < self.src.len() && self.src[self.pos] == b']' {
                    self.pos += 1;
                    return Some(JsonValue::Array(arr));
                }
                while self.pos < self.src.len() {
                    let elem = self.parse_value(depth + 1)?;
                    arr.push(elem);
                    self.skip_ws();
                    if self.pos < self.src.len() && self.src[self.pos] == b',' {
                        self.pos += 1;
                        continue;
                    }
                    if self.pos < self.src.len() && self.src[self.pos] == b']' {
                        self.pos += 1;
                        return Some(JsonValue::Array(arr));
                    }
                    return None;
                }
                None
            }
            _ => {
                if self.src[self.pos..].starts_with(b"true") {
                    self.pos += 4;
                    return Some(JsonValue::Bool(true));
                }
                if self.src[self.pos..].starts_with(b"false") {
                    self.pos += 5;
                    return Some(JsonValue::Bool(false));
                }
                if self.src[self.pos..].starts_with(b"null") {
                    self.pos += 4;
                    return Some(JsonValue::Null);
                }
                self.parse_number()
            }
        }
    }

    fn parse_root(&mut self) -> Option<JsonValue> {
        self.skip_ws();
        let val = self.parse_value(0)?;
        self.skip_ws();
        if self.pos == self.src.len() {
            Some(val)
        } else {
            None
        }
    }
}

fn extract_sha256_hex(digest_field: &str) -> String {
    let low = digest_field.to_ascii_lowercase();
    let Some(hex) = low.strip_prefix("sha256:") else {
        return String::new();
    };
    if hex.len() != 64 {
        return String::new();
    }
    if hex
        .bytes()
        .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
    {
        hex.to_string()
    } else {
        String::new()
    }
}

pub fn parse_github_release_json(json_utf8: &str) -> Result<GitHubReleaseInfo, String> {
    let mut parser = MiniJsonParser::new(json_utf8.as_bytes());
    let Some(root_val) = parser.parse_root() else {
        return Err("無法解析 GitHub Releases JSON 回應格式。".to_string());
    };
    let Some(root) = root_val.as_object() else {
        return Err("無法解析 GitHub Releases JSON 回應格式。".to_string());
    };

    let get_str = |o: &BTreeMap<String, JsonValue>, key: &str| -> String {
        o.get(key)
            .and_then(JsonValue::as_str)
            .unwrap_or("")
            .to_string()
    };
    let get_bool = |o: &BTreeMap<String, JsonValue>, key: &str| -> bool {
        o.get(key).map(|v| v.as_bool(false)).unwrap_or(false)
    };
    let get_uint = |o: &BTreeMap<String, JsonValue>, key: &str| -> u64 {
        o.get(key).map(|v| v.as_uint(0)).unwrap_or(0)
    };

    let mut info = GitHubReleaseInfo {
        tag_name: get_str(root, "tag_name"),
        ..GitHubReleaseInfo::default()
    };
    if info.tag_name.is_empty() {
        let api_msg = get_str(root, "message");
        return Err(if api_msg.is_empty() {
            "GitHub Releases 回應缺少 tag_name 欄位。".to_string()
        } else {
            format!("GitHub API 回應：{api_msg}")
        });
    }

    info.title = get_str(root, "name");
    if info.title.is_empty() {
        info.title = info.tag_name.clone();
    }
    info.html_url = get_str(root, "html_url");
    info.published_at = get_str(root, "published_at");
    info.body_markdown = get_str(root, "body");
    info.draft = get_bool(root, "draft");
    info.prerelease = get_bool(root, "prerelease");

    if let Some(assets) = root.get("assets").and_then(JsonValue::as_array) {
        for item in assets {
            let Some(ao) = item.as_object() else {
                continue;
            };
            let asset = ReleaseAssetInfo {
                name: get_str(ao, "name"),
                browser_download_url: get_str(ao, "browser_download_url"),
                size_bytes: get_uint(ao, "size"),
                sha256_hex: extract_sha256_hex(&get_str(ao, "digest")),
            };
            if asset.name.is_empty() || asset.browser_download_url.is_empty() {
                continue;
            }
            let low_name = asset.name.to_ascii_lowercase();
            if low_name.ends_with(".exe") {
                if low_name.contains("setup") || info.setup_exe.browser_download_url.is_empty() {
                    info.setup_exe = asset.clone();
                }
            } else if low_name.ends_with(".zip")
                && (low_name.contains("portable")
                    || info.portable_zip.browser_download_url.is_empty())
            {
                info.portable_zip = asset.clone();
            }
            info.assets.push(asset);
        }
    }

    Ok(info)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn semver_ordering_and_prerelease() {
        assert!(is_remote_version_newer("3.1.0", "v3.1.1"));
        assert!(!is_remote_version_newer("v3.1.1", "3.1.1"));
        assert!(is_remote_version_newer("3.2.0-rc1", "v3.2.0"));
        assert!(!is_remote_version_newer("invalid", "v3.2.0"));
    }

    #[test]
    fn parse_github_release_json_assets_and_unicode() {
        let json = r#"{
            "tag_name": "v3.2.0",
            "name": "TJCap v3.2.0 \u66f4\u65b0",
            "html_url": "https://github.com/joey971018yt/TJCap-Vcam/releases/tag/v3.2.0",
            "published_at": "2026-12-25T00:00:00Z",
            "body": "Notes",
            "draft": false,
            "prerelease": false,
            "assets": [
                {
                    "name": "TJCap-Setup-v3.2.0.exe",
                    "browser_download_url": "https://github.com/x/y/releases/download/v3.2.0/TJCap-Setup-v3.2.0.exe",
                    "size": 123456,
                    "digest": "sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
                },
                {
                    "name": "TJCap-Portable-v3.2.0.zip",
                    "browser_download_url": "https://github.com/x/y/releases/download/v3.2.0/TJCap-Portable-v3.2.0.zip",
                    "size": 98765
                }
            ]
        }"#;
        let info = parse_github_release_json(json).expect("valid release json");
        assert_eq!(info.tag_name, "v3.2.0");
        assert_eq!(info.title, "TJCap v3.2.0 更新");
        assert_eq!(info.setup_exe.name, "TJCap-Setup-v3.2.0.exe");
        assert_eq!(info.setup_exe.sha256_hex.len(), 64);
        assert_eq!(info.portable_zip.name, "TJCap-Portable-v3.2.0.zip");
        assert_eq!(info.assets.len(), 2);
    }
}

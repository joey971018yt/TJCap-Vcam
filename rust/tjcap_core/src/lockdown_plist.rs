//! Lightweight XML Property List (plist v1.0), Base64, and 4-byte Big-Endian framing
//! codec for Apple `lockdownd` over `usbmux` TCP port 62078.

use std::collections::BTreeMap;

const BASE64_ALPHABET: &[u8; 64] =
    b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
const MAX_PLIST_NESTING_DEPTH: usize = 32;
const MAX_LOCKDOWN_FRAME_BYTES: usize = 4 * 1024 * 1024;

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum PlistNode {
    None,
    Bool(bool),
    Int(i64),
    String(String),
    Data(Vec<u8>),
    Dict(BTreeMap<String, PlistNode>),
    Array(Vec<PlistNode>),
}

pub type PlistDict = BTreeMap<String, PlistNode>;

pub fn base64_encode(data: &[u8], wrap_64: bool) -> String {
    let cap = data.len().div_ceil(3) * 4 + if wrap_64 { data.len() / 48 + 2 } else { 0 };
    let mut out = String::with_capacity(cap);
    let mut col = 0usize;

    let mut push_ch = |c: char| {
        out.push(c);
        if wrap_64 {
            col += 1;
            if col == 64 {
                out.push('\n');
                col = 0;
            }
        }
    };

    let mut i = 0usize;
    while i + 3 <= data.len() {
        let v = (u32::from(data[i]) << 16)
            | (u32::from(data[i + 1]) << 8)
            | u32::from(data[i + 2]);
        push_ch(BASE64_ALPHABET[((v >> 18) & 0x3F) as usize] as char);
        push_ch(BASE64_ALPHABET[((v >> 12) & 0x3F) as usize] as char);
        push_ch(BASE64_ALPHABET[((v >> 6) & 0x3F) as usize] as char);
        push_ch(BASE64_ALPHABET[(v & 0x3F) as usize] as char);
        i += 3;
    }

    match data.len() - i {
        1 => {
            let v = u32::from(data[i]) << 16;
            push_ch(BASE64_ALPHABET[((v >> 18) & 0x3F) as usize] as char);
            push_ch(BASE64_ALPHABET[((v >> 12) & 0x3F) as usize] as char);
            push_ch('=');
            push_ch('=');
        }
        2 => {
            let v = (u32::from(data[i]) << 16) | (u32::from(data[i + 1]) << 8);
            push_ch(BASE64_ALPHABET[((v >> 18) & 0x3F) as usize] as char);
            push_ch(BASE64_ALPHABET[((v >> 12) & 0x3F) as usize] as char);
            push_ch(BASE64_ALPHABET[((v >> 6) & 0x3F) as usize] as char);
            push_ch('=');
        }
        _ => {}
    }

    out
}

pub fn base64_decode(b64: &str) -> Option<Vec<u8>> {
    let mut out = Vec::with_capacity((b64.len() * 3) / 4);
    let mut accum: u32 = 0;
    let mut bits: i32 = 0;
    let mut seen_pad = false;

    for b in b64.bytes() {
        if b.is_ascii_whitespace() {
            continue;
        }
        if b == b'=' {
            seen_pad = true;
            continue;
        }
        if seen_pad {
            return None;
        }
        let v: u32 = match b {
            b'A'..=b'Z' => u32::from(b - b'A'),
            b'a'..=b'z' => u32::from(b - b'a' + 26),
            b'0'..=b'9' => u32::from(b - b'0' + 52),
            b'+' => 62,
            b'/' => 63,
            _ => return None,
        };
        accum = (accum << 6) | v;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            out.push(((accum >> bits) & 0xFF) as u8);
        }
    }
    Some(out)
}

fn append_xml_escaped(out: &mut String, s: &str) {
    for c in s.chars() {
        match c {
            '&' => out.push_str("&amp;"),
            '<' => out.push_str("&lt;"),
            '>' => out.push_str("&gt;"),
            '"' => out.push_str("&quot;"),
            '\'' => out.push_str("&apos;"),
            _ => out.push(c),
        }
    }
}

fn unescape_xml_entities(s: &str) -> String {
    let bytes = s.as_bytes();
    let mut out = String::with_capacity(s.len());
    let mut i = 0usize;
    while i < bytes.len() {
        if bytes[i] == b'&' {
            if let Some(rel_semi) = bytes[i + 1..].iter().position(|&b| b == b';') {
                let semi = i + 1 + rel_semi;
                if semi - i <= 10 {
                    let ent = &s[i + 1..semi];
                    let replaced = match ent {
                        "amp" => Some('&'),
                        "lt" => Some('<'),
                        "gt" => Some('>'),
                        "quot" => Some('"'),
                        "apos" => Some('\''),
                        _ if ent.starts_with('#') => {
                            let code = if let Some(hex) =
                                ent.strip_prefix("#x").or_else(|| ent.strip_prefix("#X"))
                            {
                                u32::from_str_radix(hex, 16).ok()
                            } else {
                                ent[1..].parse::<u32>().ok()
                            };
                            code.filter(|&c| c > 0 && c <= 0x7F).map(|c| c as u8 as char)
                        }
                        _ => None,
                    };
                    if let Some(ch) = replaced {
                        out.push(ch);
                        i = semi + 1;
                        continue;
                    }
                }
            }
        }
        // Advance one UTF-8 character safely
        if let Some(ch) = s[i..].chars().next() {
            out.push(ch);
            i += ch.len_utf8();
        } else {
            break;
        }
    }
    out
}

fn push_tabs(out: &mut String, depth: usize) {
    for _ in 0..depth {
        out.push('\t');
    }
}

fn serialize_node_xml(out: &mut String, node: &PlistNode, indent: usize) {
    match node {
        PlistNode::None => {}
        PlistNode::Bool(b) => {
            push_tabs(out, indent);
            out.push_str(if *b { "<true/>\n" } else { "<false/>\n" });
        }
        PlistNode::Int(v) => {
            push_tabs(out, indent);
            out.push_str("<integer>");
            out.push_str(&v.to_string());
            out.push_str("</integer>\n");
        }
        PlistNode::String(s) => {
            push_tabs(out, indent);
            out.push_str("<string>");
            append_xml_escaped(out, s);
            out.push_str("</string>\n");
        }
        PlistNode::Data(d) => {
            push_tabs(out, indent);
            out.push_str("<data>\n");
            let b64 = base64_encode(d, true);
            for line in b64.split('\n') {
                if !line.is_empty() {
                    push_tabs(out, indent);
                    out.push_str(line);
                    out.push('\n');
                }
            }
            push_tabs(out, indent);
            out.push_str("</data>\n");
        }
        PlistNode::Dict(dict) => {
            if dict.is_empty() {
                push_tabs(out, indent);
                out.push_str("<dict/>\n");
                return;
            }
            push_tabs(out, indent);
            out.push_str("<dict>\n");
            for (k, v) in dict {
                push_tabs(out, indent + 1);
                out.push_str("<key>");
                append_xml_escaped(out, k);
                out.push_str("</key>\n");
                serialize_node_xml(out, v, indent + 1);
            }
            push_tabs(out, indent);
            out.push_str("</dict>\n");
        }
        PlistNode::Array(arr) => {
            if arr.is_empty() {
                push_tabs(out, indent);
                out.push_str("<array/>\n");
                return;
            }
            push_tabs(out, indent);
            out.push_str("<array>\n");
            for elem in arr {
                serialize_node_xml(out, elem, indent + 1);
            }
            push_tabs(out, indent);
            out.push_str("</array>\n");
        }
    }
}

pub fn serialize_lockdown_xml_plist(root_dict: &PlistDict) -> String {
    let mut xml = String::from(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n\
         <!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n\
         <plist version=\"1.0\">\n",
    );
    serialize_node_xml(&mut xml, &PlistNode::Dict(root_dict.clone()), 0);
    xml.push_str("</plist>\n");
    xml
}

struct XmlPlistParser<'a> {
    src: &'a str,
    pos: usize,
}

impl<'a> XmlPlistParser<'a> {
    fn new(src: &'a str) -> Self {
        Self { src, pos: 0 }
    }

    fn rest(&self) -> &'a str {
        &self.src[self.pos..]
    }

    fn starts_with(&self, prefix: &str) -> bool {
        self.rest().starts_with(prefix)
    }

    fn skip_whitespace_and_comments(&mut self) -> bool {
        let bytes = self.src.as_bytes();
        while self.pos < bytes.len() {
            while self.pos < bytes.len() && bytes[self.pos].is_ascii_whitespace() {
                self.pos += 1;
            }
            if self.starts_with("<!--") {
                if let Some(rel) = self.src[self.pos + 4..].find("-->") {
                    self.pos = self.pos + 4 + rel + 3;
                    continue;
                } else {
                    self.pos = bytes.len();
                    return false;
                }
            }
            break;
        }
        self.pos < bytes.len()
    }

    fn skip_declaration_tag(&mut self) -> Result<(), String> {
        if self.starts_with("<?") {
            let Some(rel) = self.src[self.pos + 2..].find("?>") else {
                return Err("Unclosed XML processing instruction".to_string());
            };
            self.pos = self.pos + 2 + rel + 2;
            return Ok(());
        }
        let bytes = self.src.as_bytes();
        let mut depth = 0i32;
        while self.pos < bytes.len() {
            let b = bytes[self.pos];
            self.pos += 1;
            if b == b'<' {
                depth += 1;
            } else if b == b'>' {
                depth -= 1;
                if depth <= 0 {
                    return Ok(());
                }
            }
        }
        Err("Unclosed DOCTYPE declaration".to_string())
    }

    fn read_tag(&mut self) -> Result<(String, bool, bool), String> {
        if !self.skip_whitespace_and_comments() || !self.starts_with("<") {
            return Err("Expected XML opening '<'".to_string());
        }
        self.pos += 1;
        let bytes = self.src.as_bytes();
        let mut is_closing = false;
        let mut self_closing = false;
        if self.pos < bytes.len() && bytes[self.pos] == b'/' {
            is_closing = true;
            self.pos += 1;
        }
        let start = self.pos;
        while self.pos < bytes.len()
            && !bytes[self.pos].is_ascii_whitespace()
            && bytes[self.pos] != b'>'
            && bytes[self.pos] != b'/'
        {
            self.pos += 1;
        }
        let name = self.src[start..self.pos].to_string();
        while self.pos < bytes.len() && bytes[self.pos] != b'>' {
            if bytes[self.pos] == b'/' {
                self_closing = true;
            }
            self.pos += 1;
        }
        if self.pos >= bytes.len() || bytes[self.pos] != b'>' {
            return Err(format!("Unclosed XML tag <{name}>"));
        }
        self.pos += 1;
        if name.is_empty() {
            return Err("Empty XML tag name".to_string());
        }
        Ok((name, is_closing, self_closing))
    }

    fn read_text_until_close_tag(&mut self, tag_name: &str) -> Result<&'a str, String> {
        let close_pat = format!("</{tag_name}>");
        let Some(rel) = self.rest().find(&close_pat) else {
            return Err(format!("Missing closing tag {close_pat}"));
        };
        let raw = &self.src[self.pos..self.pos + rel];
        self.pos += rel + close_pat.len();
        Ok(raw)
    }

    fn parse_int_prefix(raw: &str) -> i64 {
        let trimmed = raw.trim_start();
        let mut end = 0usize;
        for (idx, b) in trimmed.bytes().enumerate() {
            if idx == 0 && (b == b'+' || b == b'-') {
                end = 1;
            } else if b.is_ascii_digit() {
                end = idx + 1;
            } else {
                break;
            }
        }
        trimmed[..end].parse::<i64>().unwrap_or(0)
    }

    fn parse_value(&mut self, depth: usize) -> Result<PlistNode, String> {
        if depth > MAX_PLIST_NESTING_DEPTH {
            return Err("Plist nesting depth exceeded limit".to_string());
        }
        let (tag, closing, self_closing) = self.read_tag()?;
        if closing {
            return Err(format!("Unexpected closing tag </{tag}>"));
        }

        match tag.as_str() {
            "true" => Ok(PlistNode::Bool(true)),
            "false" => Ok(PlistNode::Bool(false)),
            "string" | "date" => {
                if self_closing {
                    return Ok(PlistNode::String(String::new()));
                }
                let raw = self.read_text_until_close_tag(&tag)?;
                Ok(PlistNode::String(unescape_xml_entities(raw)))
            }
            "integer" | "real" => {
                if self_closing {
                    return Ok(PlistNode::Int(0));
                }
                let raw = self.read_text_until_close_tag(&tag)?;
                Ok(PlistNode::Int(Self::parse_int_prefix(raw)))
            }
            "data" => {
                if self_closing {
                    return Ok(PlistNode::Data(Vec::new()));
                }
                let raw = self.read_text_until_close_tag(&tag)?;
                let decoded =
                    base64_decode(raw).ok_or_else(|| "Invalid Base64 inside <data> element".to_string())?;
                Ok(PlistNode::Data(decoded))
            }
            "dict" => {
                let mut dict = BTreeMap::new();
                if self_closing {
                    return Ok(PlistNode::Dict(dict));
                }
                loop {
                    if !self.skip_whitespace_and_comments() {
                        return Err("Unexpected EOF inside <dict>".to_string());
                    }
                    if self.starts_with("</dict>") {
                        self.pos += 7;
                        break;
                    }
                    let (ktag, kclose, kself) = self.read_tag()?;
                    if kclose || ktag != "key" {
                        return Err("Expected <key> inside <dict>".to_string());
                    }
                    let key_raw = if kself {
                        ""
                    } else {
                        self.read_text_until_close_tag("key")?
                    };
                    let key = unescape_xml_entities(key_raw);
                    let val = self.parse_value(depth + 1)?;
                    dict.insert(key, val);
                }
                Ok(PlistNode::Dict(dict))
            }
            "array" => {
                let mut arr = Vec::new();
                if self_closing {
                    return Ok(PlistNode::Array(arr));
                }
                loop {
                    if !self.skip_whitespace_and_comments() {
                        return Err("Unexpected EOF inside <array>".to_string());
                    }
                    if self.starts_with("</array>") {
                        self.pos += 8;
                        break;
                    }
                    let elem = self.parse_value(depth + 1)?;
                    arr.push(elem);
                }
                Ok(PlistNode::Array(arr))
            }
            _ => Err(format!("Unsupported plist tag: <{tag}>")),
        }
    }

    fn parse_root_dict(&mut self) -> Result<PlistDict, String> {
        while self.skip_whitespace_and_comments() {
            if self.starts_with("<?")
                || self.starts_with("<!DOCTYPE")
                || self.starts_with("<!doctype")
            {
                self.skip_declaration_tag()?;
                continue;
            }
            break;
        }
        if self.starts_with("<plist") {
            let Some(rel) = self.rest().find('>') else {
                return Err("Unclosed <plist> tag".to_string());
            };
            self.pos += rel + 1;
        }
        let root = self.parse_value(0)?;
        match root {
            PlistNode::Dict(d) => Ok(d),
            _ => Err("Root plist element is not a <dict>".to_string()),
        }
    }
}

pub fn parse_lockdown_xml_plist(xml: &str) -> Result<PlistDict, String> {
    let mut parser = XmlPlistParser::new(xml);
    parser.parse_root_dict()
}

pub fn frame_lockdown_packet(root_dict: &PlistDict) -> Vec<u8> {
    let xml = serialize_lockdown_xml_plist(root_dict);
    let len = xml.len() as u32;
    let mut pkt = Vec::with_capacity(4 + xml.len());
    pkt.extend_from_slice(&len.to_be_bytes());
    pkt.extend_from_slice(xml.as_bytes());
    pkt
}

pub enum PopLockdownOutcome {
    Incomplete,
    Parsed { consumed: usize, dict: PlistDict },
    Error { consumed: usize, clear_all: bool, error: String },
}

pub fn try_pop_lockdown_packet(rx_stream: &[u8]) -> PopLockdownOutcome {
    if rx_stream.len() < 4 {
        return PopLockdownOutcome::Incomplete;
    }
    let body_len = u32::from_be_bytes([rx_stream[0], rx_stream[1], rx_stream[2], rx_stream[3]])
        as usize;
    if body_len == 0 || body_len > MAX_LOCKDOWN_FRAME_BYTES {
        return PopLockdownOutcome::Error {
            consumed: 0,
            clear_all: true,
            error: format!("Invalid lockdownd plist frame size: {body_len}"),
        };
    }
    let total_needed = match 4usize.checked_add(body_len) {
        Some(n) => n,
        None => {
            return PopLockdownOutcome::Error {
                consumed: 0,
                clear_all: true,
                error: format!("Invalid lockdownd plist frame size: {body_len}"),
            };
        }
    };
    if rx_stream.len() < total_needed {
        return PopLockdownOutcome::Incomplete;
    }

    let xml_bytes = &rx_stream[4..total_needed];
    match std::str::from_utf8(xml_bytes) {
        Ok(xml_str) => match parse_lockdown_xml_plist(xml_str) {
            Ok(dict) => PopLockdownOutcome::Parsed {
                consumed: total_needed,
                dict,
            },
            Err(error) => PopLockdownOutcome::Error {
                consumed: total_needed,
                clear_all: false,
                error,
            },
        },
        Err(_) => PopLockdownOutcome::Error {
            consumed: total_needed,
            clear_all: false,
            error: "Invalid UTF-8 in lockdownd XML plist".to_string(),
        },
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn base64_roundtrip_and_invalid_reject() {
        let raw = b"Hello TJCap Lockdown PairRecord \x00\xFF\x80!";
        let enc = base64_encode(raw, true);
        let dec = base64_decode(&enc).expect("valid b64");
        assert_eq!(dec, raw);
        assert_eq!(base64_decode("AB=C"), None);
        assert_eq!(base64_decode("@@!!"), None);
    }

    #[test]
    fn xml_plist_and_framing_roundtrip() {
        let mut nested = PlistDict::new();
        nested.insert("Flag".into(), PlistNode::Bool(true));
        nested.insert("Cert".into(), PlistNode::Data(vec![1, 2, 3, 4, 5]));
        nested.insert("Esc".into(), PlistNode::String("a < b & \"c\"".into()));

        let mut root = PlistDict::new();
        root.insert("Request".into(), PlistNode::String("Pair".into()));
        root.insert("Version".into(), PlistNode::Int(2));
        root.insert("PairRecord".into(), PlistNode::Dict(nested));
        root.insert(
            "Tags".into(),
            PlistNode::Array(vec![PlistNode::String("ios".into()), PlistNode::Bool(false)]),
        );

        let framed = frame_lockdown_packet(&root);
        match try_pop_lockdown_packet(&framed[..10]) {
            PopLockdownOutcome::Incomplete => {}
            _ => panic!("expected incomplete"),
        }
        match try_pop_lockdown_packet(&framed) {
            PopLockdownOutcome::Parsed { consumed, dict } => {
                assert_eq!(consumed, framed.len());
                assert_eq!(dict, root);
            }
            _ => panic!("expected parsed"),
        }
    }
}

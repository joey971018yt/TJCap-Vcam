//! Fault classification, 12-stage pipeline trace analyzer/pinpoint, privacy-safe
//! report redaction, process exit code translation, and GitHub Issue URL builder.

pub const PIPELINE_STAGE_COUNT: usize = 12;

// DiagCode numeric constants matching `ios_vcam::DiagCode`
pub const DIAG_NONE: u16 = 0;
pub const DIAG_E101: u16 = 101;
pub const DIAG_E102: u16 = 102;
pub const DIAG_E103: u16 = 103;
pub const DIAG_E104: u16 = 104;
pub const DIAG_E105: u16 = 105;
pub const DIAG_E201: u16 = 201;
pub const DIAG_E202: u16 = 202;
pub const DIAG_E203: u16 = 203;
pub const DIAG_E204: u16 = 204;
pub const DIAG_E205: u16 = 205;
pub const DIAG_E206: u16 = 206;
pub const DIAG_E207: u16 = 207;
pub const DIAG_E208: u16 = 208;
pub const DIAG_E209: u16 = 209;
pub const DIAG_E301: u16 = 301;
pub const DIAG_E302: u16 = 302;
pub const DIAG_E303: u16 = 303;
pub const DIAG_E304: u16 = 304;
pub const DIAG_E305: u16 = 305;
pub const DIAG_E306: u16 = 306;
pub const DIAG_E401: u16 = 401;
pub const DIAG_E402: u16 = 402;
pub const DIAG_E403: u16 = 403;
pub const DIAG_E501: u16 = 501;
pub const DIAG_E502: u16 = 502;
pub const DIAG_E503: u16 = 503;
pub const DIAG_E504: u16 = 504;

const ALL_KNOWN_CODES: &[u16] = &[
    DIAG_E101, DIAG_E102, DIAG_E103, DIAG_E104, DIAG_E105, DIAG_E201, DIAG_E202, DIAG_E203,
    DIAG_E204, DIAG_E205, DIAG_E206, DIAG_E207, DIAG_E208, DIAG_E209, DIAG_E301, DIAG_E302,
    DIAG_E303, DIAG_E304, DIAG_E305, DIAG_E306, DIAG_E401, DIAG_E402, DIAG_E403, DIAG_E501,
    DIAG_E502, DIAG_E503, DIAG_E504,
];

pub const SEV_INFO: u8 = 0;
pub const SEV_WARNING: u8 = 1;
pub const SEV_ERROR: u8 = 2;
pub const SEV_CRITICAL: u8 = 3;

pub const STAGE_NOT_REACHED: u8 = 0;
pub const STAGE_WAITING: u8 = 1;
pub const STAGE_PASSED: u8 = 2;
pub const STAGE_SKIPPED: u8 = 3;
pub const STAGE_FAILED: u8 = 4;

const STAGE_LABELS: [(&str, &str); PIPELINE_STAGE_COUNT] = [
    ("S01 USB 裝置列舉與過濾槽位", "S01 USB Enumeration & Filter Slot"),
    ("S02 開啟代碼與即時描述子  ", "S02 Handle Open & Live Descriptors"),
    ("S03 初始 USBMux 與 TCP 連線", "S03 Initial USBMux & TCP:62078"),
    ("S04 裝置機型與 TLS 信任驗證", "S04 Device Meta & TLS Trust Verify"),
    ("S05 發送 0x52 與重列舉追蹤", "S05 Valeria 0x52 & Re-enumeration"),
    ("S06 切換 QuickTime 組態 #5 ", "S06 Select QuickTime Config #5"),
    ("S07 組態 #5 獨立信任常駐  ", "S07 Config #5 USBMux Keepalive"),
    ("S08 認領 0x2A 與非同步佇列", "S08 Claim 0x2A & Async URB Ring"),
    ("S09 QuickTime 握手 1/4 PING", "S09 QuickTime 1/4 PING"),
    ("S10 QuickTime 握手 2/4 CWPA", "S10 QuickTime 2/4 CWPA (HPD1/HPA1)"),
    ("S11 QuickTime 握手 3-4 CVRP", "S11 QuickTime 3-4/4 AFMT & CVRP"),
    ("S12 視訊封包 FEED 與解碼輸出", "S12 Video FEED & H.264 NV12 Decode"),
];

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct StageTraceEntry {
    pub stage_num: u8,
    pub state: u8,
    pub detail_utf8: String,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct PipelineTraceAnalysis {
    pub has_session: bool,
    pub failed_stage: i32,
    pub waiting_stage: i32,
    pub last_passed_stage: i32,
    pub attempt_count: i32,
    pub prior_failed_stage: i32,
    pub prior_furthest_stage: i32,
    pub prior_fail_detail_utf8: String,
    pub stages: [StageTraceEntry; PIPELINE_STAGE_COUNT],
}

fn severity_tag(sev: u8) -> &'static str {
    match sev {
        SEV_INFO => "INFO",
        SEV_WARNING => "WARN",
        SEV_CRITICAL => "CRIT",
        _ => "ERR",
    }
}

fn parse_severity_tag(sv: &str) -> u8 {
    match sv {
        "INFO" => SEV_INFO,
        "WARN" => SEV_WARNING,
        "CRIT" => SEV_CRITICAL,
        _ => SEV_ERROR,
    }
}

fn stage_state_tag(st: u8) -> &'static str {
    match st {
        STAGE_WAITING => "WAIT",
        STAGE_PASSED => "PASS",
        STAGE_SKIPPED => "SKIP",
        STAGE_FAILED => "FAIL",
        _ => "----",
    }
}

fn parse_stage_state_token(tok: &str) -> u8 {
    match tok {
        "PASS" => STAGE_PASSED,
        "WAIT" => STAGE_WAITING,
        "SKIP" => STAGE_SKIPPED,
        "FAIL" => STAGE_FAILED,
        _ => STAGE_NOT_REACHED,
    }
}

pub fn diag_short_code(code: u16) -> String {
    if ALL_KNOWN_CODES.contains(&code) {
        format!("E{code}")
    } else {
        "OK".to_string()
    }
}

pub fn parse_diag_code_token(token: &str) -> u16 {
    let tok = token
        .strip_prefix("TJCAP-")
        .or_else(|| token.strip_prefix("JCAST-"))
        .unwrap_or(token);
    if tok.len() >= 4 && (tok.starts_with('E') || tok.starts_with('e')) {
        let rest = &tok[1..];
        let mut end = 0usize;
        for b in rest.bytes() {
            if b.is_ascii_digit() {
                end += 1;
            } else {
                break;
            }
        }
        if let Ok(num) = rest[..end].parse::<u16>() {
            if ALL_KNOWN_CODES.contains(&num) {
                return num;
            }
        }
    }
    DIAG_NONE
}

pub fn classify_usb_or_transport_error(raw_err: &str) -> u16 {
    let low = raw_err.to_ascii_lowercase();
    if (low.contains("libusb-1.0.dll")
        || low.contains("libusb0.dll")
        || low.contains("adb.exe")
        || low.contains("tjcap-server.jar"))
        && (low.contains("missing")
            || low.contains("not found")
            || low.contains("failed to load")
            || low.contains("unable to load"))
    {
        return DIAG_E101;
    }
    if low.contains("server version") && low.contains("doesn't match") {
        return DIAG_E207;
    }
    if low.contains("cannot bind")
        || low.contains("5037")
        || low.contains("failed to start daemon")
        || low.contains("failed to start adb daemon")
    {
        return DIAG_E105;
    }
    if low.contains("unauthorized") || low.contains("allow usb debugging") {
        return DIAG_E305;
    }
    if low.contains("offline") || low.contains("device busy") {
        return DIAG_E209;
    }
    if low.contains("hvci")
        || low.contains("memory integrity")
        || low.contains("rollback")
        || low.contains("cm_prob")
        || low.contains("code 19")
        || low.contains("code 39")
        || low.contains("code 43")
        || low.contains("code 52")
        || low.contains("not_supported")
        || low.contains("code -12")
        || low.contains("(-12)")
    {
        return DIAG_E205;
    }
    if low.contains("busy") || low.contains("code -6") || low.contains("(-6)") {
        return DIAG_E204;
    }
    if low.contains("set_configuration") {
        return DIAG_E302;
    }
    if low.contains("forward") && low.contains("fail") {
        return DIAG_E208;
    }
    if low.contains("app_process")
        || low.contains("permission monitoring")
        || low.contains("securityexception")
        || (low.contains("push") && low.contains("tjcap-server"))
    {
        return DIAG_E306;
    }
    if low.contains("claim aoa")
        || low.contains("no usb debugging")
        || low.contains("no permissions")
        || (low.contains("usb debugging")
            && (low.contains("disabled")
                || low.contains("not enabled")
                || low.contains("missing")))
        || (low.contains("android") && low.contains("usb driver"))
    {
        return DIAG_E206;
    }
    if low.contains("entity not found")
        || low.contains("libusb_error_not_found")
        || low.contains("filter device was not exposed")
        || (low.contains("libusb_open")
            && (low.contains("code -5") || low.contains("(-5)")))
    {
        return DIAG_E202;
    }
    if low.contains("libusb_open")
        || low.contains("usb_open failed")
        || low.contains("access")
        || low.contains("code -3")
        || low.contains("(-3)")
    {
        return DIAG_E203;
    }
    if low.contains("userdeniedpairing")
        || low.contains("don't trust")
        || low.contains("passwordprotected")
        || low.contains("trust this computer")
        || low.contains("lockdownd")
        || low.contains("usbmux")
        || low.contains("standalone pairing")
    {
        return DIAG_E301;
    }
    if low.contains("subclass 0x2a") || low.contains("re-enumeration") {
        return DIAG_E301;
    }
    if low.contains("bulk in")
        || low.contains("overflow")
        || low.contains("pipe")
        || low.contains("libusb_error_io")
        || low.contains("socket closed")
        || low.contains("connection reset")
        || low.contains("recv failed")
        || low.contains("eof")
        || low.contains("disconnected")
        || low.contains("(-1)")
        || low.contains("(-4)")
        || low.contains("(-8)")
        || low.contains("(-9)")
    {
        return DIAG_E304;
    }
    DIAG_NONE
}

pub fn format_host_diag_line(code: u16, sev: u8, detail_utf8: &str) -> String {
    format!(
        "[TJCAP-DIAG|{}|{}] {}",
        diag_short_code(code),
        severity_tag(sev),
        detail_utf8
    )
}

pub fn parse_host_diag_line(line_utf8: &str) -> Option<(u16, u8, String)> {
    let rest = line_utf8
        .strip_prefix("[TJCAP-DIAG|")
        .or_else(|| line_utf8.strip_prefix("[JCAST-DIAG|"))?;
    let close_br = rest.find(']')?;
    let header = &rest[..close_br];
    let pipe_pos = header.find('|')?;
    let code_tok = &header[..pipe_pos];
    let sev_tok = &header[pipe_pos + 1..];

    let code = parse_diag_code_token(code_tok);
    if code == DIAG_NONE {
        return None;
    }
    let detail = rest[close_br + 1..].trim_start_matches(' ');
    Some((code, parse_severity_tag(sev_tok), detail.to_string()))
}

pub fn format_host_stage_line(stage_num: u8, state: u8, detail_utf8: &str) -> String {
    let clamped = if (1..=PIPELINE_STAGE_COUNT as u8).contains(&stage_num) {
        stage_num
    } else {
        1
    };
    format!(
        "[Stage S{:02}|{}] {}",
        clamped,
        stage_state_tag(state),
        detail_utf8
    )
}

fn reset_pipeline_stages(tr: &mut PipelineTraceAnalysis) {
    tr.failed_stage = 0;
    tr.waiting_stage = 0;
    tr.last_passed_stage = 0;
    for (i, slot) in tr.stages.iter_mut().enumerate() {
        slot.stage_num = (i + 1) as u8;
        slot.state = STAGE_NOT_REACHED;
        slot.detail_utf8.clear();
    }
}

pub fn analyze_log_into_pipeline_trace(log_utf8: &str) -> PipelineTraceAnalysis {
    let mut tr = PipelineTraceAnalysis::default();
    reset_pipeline_stages(&mut tr);

    for raw_line in log_utf8.split('\n') {
        let line = raw_line.strip_suffix('\r').unwrap_or(raw_line);

        if line.contains("[啟動] 有線擷取")
            || line.contains("[啟動] iOS 有線擷取")
            || line.contains("[啟動] Android 有線擷取")
            || line.contains("[Start] Wired capture")
            || line.contains("[Start] iOS wired capture")
            || line.contains("[Start] Android wired capture")
        {
            reset_pipeline_stages(&mut tr);
            tr.has_session = true;
            tr.attempt_count = 0;
            tr.prior_failed_stage = 0;
            tr.prior_furthest_stage = 0;
            tr.prior_fail_detail_utf8.clear();
        } else if (line.contains("[Host] Waiting for iPhone")
            || line.contains("[Host] Waiting for Android"))
            && !tr.has_session
        {
            tr.has_session = true;
        }

        if let Some(sp) = line.find("[Stage S") {
            let bytes = line.as_bytes();
            if sp + 11 <= bytes.len() {
                let d0 = bytes[sp + 8];
                let d1 = bytes[sp + 9];
                if d0.is_ascii_digit() && d1.is_ascii_digit() && bytes[sp + 10] == b'|' {
                    let snum = usize::from(d0 - b'0') * 10 + usize::from(d1 - b'0');
                    if (1..=PIPELINE_STAGE_COUNT).contains(&snum) {
                        if let Some(rel_close) = line[sp + 11..].find(']') {
                            let close_br = sp + 11 + rel_close;
                            let st_tok = &line[sp + 11..close_br];
                            let st = parse_stage_state_token(st_tok);
                            if st != STAGE_NOT_REACHED {
                                let detail = line[close_br + 1..].trim_start_matches(' ');
                                tr.has_session = true;
                                if snum == 1 {
                                    let mut furthest = 0i32;
                                    let mut failed = 0i32;
                                    for (k, slot) in tr.stages.iter().enumerate() {
                                        if slot.state != STAGE_NOT_REACHED {
                                            furthest = (k + 1) as i32;
                                        }
                                        if slot.state == STAGE_FAILED && failed == 0 {
                                            failed = (k + 1) as i32;
                                        }
                                    }
                                    if furthest >= 2 || failed != 0 {
                                        tr.prior_furthest_stage = furthest;
                                        tr.prior_failed_stage = failed;
                                        tr.prior_fail_detail_utf8 = if failed != 0 {
                                            tr.stages[(failed - 1) as usize].detail_utf8.clone()
                                        } else {
                                            String::new()
                                        };
                                        reset_pipeline_stages(&mut tr);
                                        tr.attempt_count += 1;
                                    } else if tr.attempt_count == 0 {
                                        tr.attempt_count = 1;
                                    }
                                }
                                let slot = &mut tr.stages[snum - 1];
                                slot.state = st;
                                slot.detail_utf8.clear();
                                slot.detail_utf8.push_str(detail);
                            }
                        }
                    }
                }
            }
        }
    }

    for (i, slot) in tr.stages.iter().enumerate() {
        let num = (i + 1) as i32;
        if slot.state == STAGE_PASSED || slot.state == STAGE_SKIPPED {
            tr.last_passed_stage = num;
        } else if slot.state == STAGE_FAILED && tr.failed_stage == 0 {
            tr.failed_stage = num;
        } else if slot.state == STAGE_WAITING {
            tr.waiting_stage = num;
        }
    }
    tr
}

pub fn format_pipeline_trace_report(trace: &PipelineTraceAnalysis, en: bool) -> String {
    let mut out = String::with_capacity(2048);

    if !trace.has_session {
        out.push_str(if en {
            "- No wired capture attempt recorded in this session yet (click 'Start Capture' first to record full S01..S12 trace).\n"
        } else {
            "- 本次執行尚未發起有線擷取（請先點擊一次「開始擷取」，系統即會完整記錄 S01..S12 每一步驟狀態與回傳碼）。\n"
        });
        return out;
    }

    if trace.failed_stage >= 1 && trace.failed_stage <= PIPELINE_STAGE_COUNT as i32 {
        let idx = (trace.failed_stage - 1) as usize;
        let slot = &trace.stages[idx];
        let lbl = STAGE_LABELS[idx];
        out.push_str(if en {
            ">>> EXACT FAILURE STAGE: "
        } else {
            ">>> 明確故障環節定位："
        });
        out.push_str(if en { lbl.1 } else { lbl.0 });
        if !slot.detail_utf8.is_empty() {
            out.push_str(" — ");
            out.push_str(&slot.detail_utf8);
        }
        out.push('\n');
    } else if trace.waiting_stage >= 1
        && trace.waiting_stage <= PIPELINE_STAGE_COUNT as i32
        && trace.stages[PIPELINE_STAGE_COUNT - 1].state != STAGE_PASSED
    {
        let idx = (trace.waiting_stage - 1) as usize;
        let slot = &trace.stages[idx];
        let lbl = STAGE_LABELS[idx];
        out.push_str(if en {
            ">>> CURRENT STALLED / WAITING STAGE: "
        } else {
            ">>> 目前停留／等待環節："
        });
        out.push_str(if en { lbl.1 } else { lbl.0 });
        if !slot.detail_utf8.is_empty() {
            out.push_str(" — ");
            out.push_str(&slot.detail_utf8);
        }
        out.push('\n');
    } else if trace.stages[PIPELINE_STAGE_COUNT - 1].state == STAGE_PASSED {
        out.push_str(if en {
            ">>> ALL 12 STAGES PASSED: Live video frames decoded & published successfully.\n"
        } else {
            ">>> 全部 12 階段皆已通過：視訊影格已成功解碼並輸出至共享記憶體。\n"
        });
    }

    if trace.attempt_count > 1 {
        out.push_str(if en {
            "- Connection attempts in this capture session: "
        } else {
            "- 本次擷取期間主機已重試連線次數："
        });
        out.push_str(&trace.attempt_count.to_string());
        out.push_str(if en {
            " (checklist below shows the LATEST attempt)\n"
        } else {
            " 次（下方清單顯示「最新一次」嘗試）\n"
        });
        if trace.prior_furthest_stage >= 1
            && trace.prior_furthest_stage <= PIPELINE_STAGE_COUNT as i32
        {
            let lbl = STAGE_LABELS[(trace.prior_furthest_stage - 1) as usize];
            out.push_str(if en {
                "- Previous attempt reached up to: "
            } else {
                "- 上一次嘗試最遠到達："
            });
            out.push_str(if en { lbl.1 } else { lbl.0 });
            out.push('\n');
        }
        if trace.prior_failed_stage >= 1
            && trace.prior_failed_stage <= PIPELINE_STAGE_COUNT as i32
        {
            let lbl = STAGE_LABELS[(trace.prior_failed_stage - 1) as usize];
            out.push_str(if en {
                "- Previous attempt failed at: "
            } else {
                "- 上一次嘗試故障於："
            });
            out.push_str(if en { lbl.1 } else { lbl.0 });
            if !trace.prior_fail_detail_utf8.is_empty() {
                out.push_str(" — ");
                out.push_str(&trace.prior_fail_detail_utf8);
            }
            out.push('\n');
        }
    }

    for (i, slot) in trace.stages.iter().enumerate() {
        let lbl = STAGE_LABELS[i];
        out.push_str("  [");
        out.push_str(stage_state_tag(slot.state));
        out.push_str("] ");
        out.push_str(if en { lbl.1 } else { lbl.0 });
        out.push_str(" : ");
        if !slot.detail_utf8.is_empty() {
            out.push_str(&slot.detail_utf8);
        } else if slot.state == STAGE_NOT_REACHED {
            out.push_str(if en {
                "(Not reached)"
            } else {
                "（尚未進入此階段）"
            });
        }
        out.push('\n');
    }

    out
}

pub fn describe_process_exit_code(exit_code: u32, en: bool) -> String {
    let prefix = format!("0x{exit_code:08X} ({exit_code})");
    let desc = match exit_code {
        0 => {
            if en {
                " — Normal exit"
            } else {
                " — 正常結束"
            }
        }
        1 => {
            if en {
                " — Initialization error (see TJCAP-E code above, e.g. missing files, USB driver, ADB, or shared memory failure)"
            } else {
                " — 初始化錯誤（請查看上方對應 TJCAP-E 錯誤碼，如缺少檔案、USB 驅動、ADB 或共享記憶體失敗）"
            }
        }
        0xC000_0135 => {
            if en {
                " — STATUS_DLL_NOT_FOUND (missing required system DLL or incomplete ZIP extraction)"
            } else {
                " — STATUS_DLL_NOT_FOUND（系統缺少必要系統 DLL 或未完整解壓縮程式資料夾）"
            }
        }
        0xC000_007B => {
            if en {
                " — STATUS_INVALID_IMAGE_FORMAT (32/64-bit DLL mismatch or corrupted file)"
            } else {
                " — STATUS_INVALID_IMAGE_FORMAT（32/64 位元 DLL 混用或檔案損毀）"
            }
        }
        0xC000_0005 => {
            if en {
                " — STATUS_ACCESS_VIOLATION (memory access violation, possibly GPU driver or external module fault)"
            } else {
                " — STATUS_ACCESS_VIOLATION（記憶體存取違規，可能為顯示卡驅動或外部元件異常）"
            }
        }
        0xC000_0409 => {
            if en {
                " — STATUS_STACK_BUFFER_OVERRUN / FAST_FAIL (security mitigation triggered)"
            } else {
                " — STATUS_STACK_BUFFER_OVERRUN / FAST_FAIL（安全防護攔截異常狀態）"
            }
        }
        _ => {
            if en {
                " — Unexpected exit code"
            } else {
                " — 非預期結束代碼"
            }
        }
    };
    format!("{prefix}{desc}")
}

fn find_ascii_case_insensitive(haystack: &[u8], needle_lower: &[u8], from: usize) -> Option<usize> {
    if needle_lower.is_empty() || from + needle_lower.len() > haystack.len() {
        return None;
    }
    let last = haystack.len() - needle_lower.len();
    for i in from..=last {
        let mut matched = true;
        for j in 0..needle_lower.len() {
            if haystack[i + j].to_ascii_lowercase() != needle_lower[j] {
                matched = false;
                break;
            }
        }
        if matched {
            return Some(i);
        }
    }
    None
}

fn find_bytes(haystack: &[u8], needle: &[u8], from: usize) -> Option<usize> {
    if needle.is_empty() || from + needle.len() > haystack.len() {
        return None;
    }
    haystack[from..]
        .windows(needle.len())
        .position(|w| w == needle)
        .map(|rel| from + rel)
}

#[inline]
fn is_hex_byte(b: u8) -> bool {
    b.is_ascii_hexdigit()
}

pub fn redact_sensitive_report_text(raw_utf8: &str) -> String {
    let mut s = raw_utf8.as_bytes().to_vec();

    // 1a. Mask Windows/macOS user profile directory names: Users\<name>\ or Users/<name>/
    let mut search_pos = 0usize;
    while search_pos < s.len() {
        let Some(u_pos) = find_ascii_case_insensitive(&s, b"users", search_pos) else {
            break;
        };
        let sep1 = u_pos + 5;
        if sep1 < s.len() && (s[sep1] == b'\\' || s[sep1] == b'/') {
            let name_start = sep1 + 1;
            let mut name_end = name_start;
            while name_end < s.len()
                && s[name_end] != b'\\'
                && s[name_end] != b'/'
                && s[name_end] != b'\r'
                && s[name_end] != b'\n'
                && s[name_end] != b'"'
            {
                name_end += 1;
            }
            if name_end > name_start
                && name_end < s.len()
                && (s[name_end] == b'\\' || s[name_end] == b'/')
            {
                let token = &s[name_start..name_end];
                if token != b"<USER>" && token != b"Public" && token != b"Default" {
                    s.splice(name_start..name_end, b"<USER>".iter().copied());
                    search_pos = name_start + 6;
                    continue;
                }
            }
        }
        search_pos = u_pos + 5;
    }

    // 1b. Mask Linux /home/<name>/
    search_pos = 0;
    while search_pos < s.len() {
        let Some(h_pos) = find_bytes(&s, b"/home/", search_pos) else {
            break;
        };
        let name_start = h_pos + 6;
        let mut name_end = name_start;
        while name_end < s.len()
            && s[name_end] != b'/'
            && s[name_end] != b'\r'
            && s[name_end] != b'\n'
        {
            name_end += 1;
        }
        if name_end > name_start && name_end < s.len() && s[name_end] == b'/' {
            let token = &s[name_start..name_end];
            if token != b"<USER>" {
                s.splice(name_start..name_end, b"<USER>".iter().copied());
                search_pos = name_start + 6;
                continue;
            }
        }
        search_pos = h_pos + 6;
    }

    // 2. Mask explicit "Serial=<value>", "serial=<value>", and ADB "-s <serial>" fields
    for marker in [&b"Serial="[..], &b"serial="[..], &b"-s "[..]] {
        let mlen = marker.len();
        search_pos = 0;
        while search_pos < s.len() {
            let Some(spos) = find_bytes(&s, marker, search_pos) else {
                break;
            };
            let mut val_start = spos + mlen;
            while val_start < s.len() && s[val_start] == b' ' {
                val_start += 1;
            }
            let mut val_end = val_start;
            while val_end < s.len()
                && (s[val_end].is_ascii_alphanumeric()
                    || matches!(s[val_end], b'-' | b'_' | b':' | b'.'))
            {
                val_end += 1;
            }
            let len = val_end - val_start;
            let val = &s[val_start..val_end];
            if len > 4 && val != b"N/A" && find_bytes(val, b"REDACTED", 0).is_none() {
                let mut masked = Vec::with_capacity(4 + 13);
                masked.extend_from_slice(&val[..4]);
                masked.extend_from_slice(b"****-REDACTED");
                let m_sz = masked.len();
                s.splice(val_start..val_end, masked);
                search_pos = val_start + m_sz;
            } else {
                search_pos = val_end;
            }
        }
    }

    // 3. Mask standalone 25-char dashed UDIDs, 36-char UUIDs, and 40-char hex UDIDs
    let mut i = 0usize;
    while i + 25 <= s.len() {
        // Pattern C: 36-char UUID (8-4-4-4-12) — preserve known DirectShow CLSIDs
        if i + 36 <= s.len()
            && s[i + 8] == b'-'
            && s[i + 13] == b'-'
            && s[i + 18] == b'-'
            && s[i + 23] == b'-'
        {
            let prev_hex = i > 0 && is_hex_byte(s[i - 1]);
            let next_hex = i + 36 < s.len() && is_hex_byte(s[i + 36]);
            if !prev_hex && !next_hex {
                let ok36 = (0..36).all(|k| {
                    matches!(k, 8 | 13 | 18 | 23) || is_hex_byte(s[i + k])
                });
                if ok36 {
                    let prefix8: Vec<u8> =
                        s[i..i + 8].iter().map(u8::to_ascii_lowercase).collect();
                    if prefix8 != b"8e74a2b1" && prefix8 != b"8e74a2b2" {
                        let mut masked = Vec::with_capacity(4 + 18);
                        masked.extend_from_slice(&s[i..i + 4]);
                        masked.extend_from_slice(b"****-UUID-REDACTED");
                        let m_sz = masked.len();
                        s.splice(i..i + 36, masked);
                        i += m_sz;
                        continue;
                    }
                }
            }
        }

        // Pattern A: 8 hex + '-' + 16 hex (25 chars, modern iPhone/iPad UDID)
        if s[i + 8] == b'-' {
            let ok25 = (0..25).all(|k| k == 8 || is_hex_byte(s[i + k]));
            if ok25 {
                let mut masked = Vec::with_capacity(4 + 13);
                masked.extend_from_slice(&s[i..i + 4]);
                masked.extend_from_slice(b"****-REDACTED");
                let m_sz = masked.len();
                s.splice(i..i + 25, masked);
                i += m_sz;
                continue;
            }
        }

        // Pattern B: 40 contiguous hex chars (classic Apple UDID)
        if i + 40 <= s.len() {
            let prev_hex = i > 0 && is_hex_byte(s[i - 1]);
            let next_hex = i + 40 < s.len() && is_hex_byte(s[i + 40]);
            if !prev_hex && !next_hex && s[i..i + 40].iter().all(|&b| is_hex_byte(b)) {
                let mut masked = Vec::with_capacity(4 + 13);
                masked.extend_from_slice(&s[i..i + 4]);
                masked.extend_from_slice(b"****-REDACTED");
                let m_sz = masked.len();
                s.splice(i..i + 40, masked);
                i += m_sz;
                continue;
            }
        }

        i += 1;
    }

    String::from_utf8(s).unwrap_or_else(|e| String::from_utf8_lossy(e.as_bytes()).into_owned())
}

pub fn url_encode_rfc3986(input: &str) -> String {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    let mut out = String::with_capacity(input.len() * 2);
    for b in input.bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'-' | b'_' | b'.' | b'~') {
            out.push(b as char);
        } else {
            out.push('%');
            out.push(HEX[((b >> 4) & 0x0F) as usize] as char);
            out.push(HEX[(b & 0x0F) as usize] as char);
        }
    }
    out
}

#[allow(clippy::too_many_arguments)]
pub fn build_github_new_issue_url(
    owner: &str,
    repo: &str,
    app_version: &str,
    primary_code: u16,
    code_str: &str,
    title_utf8: &str,
    short_summary_utf8: &str,
    en: bool,
) -> String {
    let mut title = format!(
        "{}{}",
        if en {
            "[Bug Report] TJCap v"
        } else {
            "[診斷回報] TJCap v"
        },
        app_version
    );
    if primary_code != DIAG_NONE {
        title.push_str(" — ");
        title.push_str(code_str);
        title.push(' ');
        title.push_str(title_utf8);
    }

    let mut body = String::new();
    if en {
        body.push_str(
            "### Summary\n\
             (Device model, iOS / Android version, USB cable/port)\n\n\
             ### Detected Status\n",
        );
        body.push_str(&format!("- Version: `v{app_version}`\n"));
        if primary_code != DIAG_NONE {
            body.push_str(&format!("- Code: `{code_str}` ({title_utf8})\n"));
        }
        if !short_summary_utf8.is_empty() {
            body.push_str("- Detail: ");
            body.push_str(&redact_sensitive_report_text(short_summary_utf8));
            body.push('\n');
        }
        body.push_str(
            "\n### Diagnostic Report (Redacted)\n\
             Report copied to clipboard — press `Ctrl + V` below:\n\n\
             ```text\n\
             (Paste diagnostic report here)\n\
             ```\n",
        );
    } else {
        body.push_str(
            "### 問題描述\n\
             （請補充裝置型號、iOS / Android 版本與使用線材）\n\n\
             ### 偵測摘要\n",
        );
        body.push_str(&format!("- 版本：`v{app_version}`\n"));
        if primary_code != DIAG_NONE {
            body.push_str(&format!("- 錯誤碼：`{code_str}` ({title_utf8})\n"));
        }
        if !short_summary_utf8.is_empty() {
            body.push_str("- 摘要：");
            body.push_str(&redact_sensitive_report_text(short_summary_utf8));
            body.push('\n');
        }
        body.push_str(
            "\n### 診斷報告（已脫敏）\n\
             報告已複製至剪貼簿，請於下方區塊按 `Ctrl + V` 貼上：\n\n\
             ```text\n\
             （按 Ctrl+V 貼上診斷報告）\n\
             ```\n",
        );
    }

    format!(
        "https://github.com/{}/{}/issues/new?title={}&body={}",
        owner,
        repo,
        url_encode_rfc3986(&title),
        url_encode_rfc3986(&body)
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn redaction_preserves_dshow_clsid_and_masks_pii() {
        let raw = "Path C:\\Users\\Alice\\Desktop\\TJCap.exe /home/bob/log \
                   Serial=00008110-001234567890ABCD \
                   HostID=12345678-1234-1234-1234-1234567890ab \
                   CLSID=8e74a2b1-1234-5678-9abc-def012345678 \
                   UDID=0123456789abcdef0123456789abcdef01234567";
        let red = redact_sensitive_report_text(raw);
        assert!(red.contains("C:\\Users\\<USER>\\Desktop\\TJCap.exe"));
        assert!(red.contains("/home/<USER>/log"));
        assert!(red.contains("Serial=0000****-REDACTED"));
        assert!(red.contains("HostID=1234****-UUID-REDACTED"));
        assert!(red.contains("CLSID=8e74a2b1-1234-5678-9abc-def012345678"));
        assert!(red.contains("UDID=0123****-REDACTED"));
        assert!(!red.contains("Alice"));
        assert!(!red.contains("bob"));
    }

    #[test]
    fn pipeline_trace_multi_attempt_pinpoint() {
        let log = "[啟動] iOS 有線擷取\n\
                   [Stage S01|PASS] found device\n\
                   [Stage S02|FAIL] LIBUSB_ERROR_ACCESS\n\
                   [Stage S01|PASS] found device retry\n\
                   [Stage S02|PASS] opened ok\n\
                   [Stage S09|WAIT] waiting PING\n";
        let tr = analyze_log_into_pipeline_trace(log);
        assert!(tr.has_session);
        assert_eq!(tr.attempt_count, 2);
        assert_eq!(tr.prior_failed_stage, 2);
        assert_eq!(tr.prior_fail_detail_utf8, "LIBUSB_ERROR_ACCESS");
        assert_eq!(tr.last_passed_stage, 2);
        assert_eq!(tr.waiting_stage, 9);
        assert_eq!(tr.failed_stage, 0);
        let report = format_pipeline_trace_report(&tr, true);
        assert!(report.contains("CURRENT STALLED / WAITING STAGE: S09"));
    }

    #[test]
    fn error_classification_and_diag_line_roundtrip() {
        assert_eq!(
            classify_usb_or_transport_error("libusb_open failed with code -3 (ACCESS)"),
            DIAG_E203
        );
        let line = format_host_diag_line(DIAG_E301, SEV_WARNING, "Device locked");
        assert_eq!(line, "[TJCAP-DIAG|E301|WARN] Device locked");
        let parsed = parse_host_diag_line(&line).expect("valid diag line");
        assert_eq!(parsed, (DIAG_E301, SEV_WARNING, "Device locked".to_string()));
    }
}

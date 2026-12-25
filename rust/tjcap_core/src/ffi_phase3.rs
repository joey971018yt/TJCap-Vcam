//! Panic-safe C ABI surface for Phase 3 modules:
//! - Apple `lockdownd` XML plist / Base64 / 4-byte BE framing
//! - SemVer & GitHub Releases JSON parser
//! - Fault diagnostics classification, 12-stage pipeline trace analyzer, PII redaction, and Issue URL builder
//!
//! # Safety Contract
//! Callers pass valid pointers matching documented lifetimes/lengths or null where optional.
//! Every entry point is wrapped in `catch_unwind`.

#![allow(clippy::missing_safety_doc, clippy::too_many_arguments)]

use std::collections::BTreeMap;
use std::ffi::c_void;
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::slice;

use crate::diagnostics::{
    analyze_log_into_pipeline_trace, build_github_new_issue_url, classify_usb_or_transport_error,
    describe_process_exit_code, format_host_diag_line, format_host_stage_line,
    format_pipeline_trace_report, parse_diag_code_token, parse_host_diag_line,
    redact_sensitive_report_text, PipelineTraceAnalysis, PIPELINE_STAGE_COUNT,
};
use crate::ffi::BytesSinkCallback;
use crate::lockdown_plist::{
    base64_decode, base64_encode, frame_lockdown_packet, parse_lockdown_xml_plist,
    serialize_lockdown_xml_plist, try_pop_lockdown_packet, PlistNode, PopLockdownOutcome,
};
use crate::updater::{
    compare_semver, is_remote_version_newer, parse_github_release_json, parse_semver,
    GitHubReleaseInfo, SemVer,
};

unsafe fn slice_from_raw<'a>(ptr: *const u8, len: usize) -> &'a [u8] {
    if len == 0 || ptr.is_null() {
        &[]
    } else {
        unsafe { slice::from_raw_parts(ptr, len) }
    }
}

unsafe fn str_from_raw<'a>(ptr: *const u8, len: usize) -> std::borrow::Cow<'a, str> {
    let bytes = unsafe { slice_from_raw(ptr, len) };
    String::from_utf8_lossy(bytes)
}

fn write_error_buf(err_buf: *mut u8, err_buf_cap: usize, msg: &str) {
    if err_buf.is_null() || err_buf_cap == 0 {
        return;
    }
    let bytes = msg.as_bytes();
    let copy_len = bytes.len().min(err_buf_cap - 1);
    unsafe {
        std::ptr::copy_nonoverlapping(bytes.as_ptr(), err_buf, copy_len);
        *err_buf.add(copy_len) = 0;
    }
}

// ============================================================================
// Lockdown XML Plist & Base64 FFI
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_base64_encode(
    data_ptr: *const u8,
    data_len: usize,
    wrap_64: u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let data = unsafe { slice_from_raw(data_ptr, data_len) };
        let encoded = base64_encode(data, wrap_64 != 0);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, encoded.as_ptr(), encoded.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_base64_decode(
    b64_ptr: *const u8,
    b64_len: usize,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let b64 = unsafe { str_from_raw(b64_ptr, b64_len) };
        let Some(decoded) = base64_decode(&b64) else {
            return 0;
        };
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, decoded.as_ptr(), decoded.len()) };
        }
        1
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn tjcap_rs_plist_node_new_none() -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| Box::into_raw(Box::new(PlistNode::None))))
        .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn tjcap_rs_plist_node_new_bool(v: u8) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(PlistNode::Bool(v != 0)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn tjcap_rs_plist_node_new_int(v: i64) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| Box::into_raw(Box::new(PlistNode::Int(v)))))
        .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_new_string(
    ptr: *const u8,
    len: usize,
) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        let s = unsafe { str_from_raw(ptr, len) }.into_owned();
        Box::into_raw(Box::new(PlistNode::String(s)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_new_data(
    ptr: *const u8,
    len: usize,
) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        let d = unsafe { slice_from_raw(ptr, len) }.to_vec();
        Box::into_raw(Box::new(PlistNode::Data(d)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn tjcap_rs_plist_node_new_dict() -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(PlistNode::Dict(BTreeMap::new())))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub extern "C" fn tjcap_rs_plist_node_new_array() -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(PlistNode::Array(Vec::new())))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_free(node: *mut PlistNode) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !node.is_null() {
            unsafe { drop(Box::from_raw(node)) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_dict_insert(
    dict_node: *mut PlistNode,
    key_ptr: *const u8,
    key_len: usize,
    val_owned: *mut PlistNode,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if val_owned.is_null() {
            return;
        }
        let val = unsafe { *Box::from_raw(val_owned) };
        if dict_node.is_null() {
            return;
        }
        if let PlistNode::Dict(map) = unsafe { &mut *dict_node } {
            let key = unsafe { str_from_raw(key_ptr, key_len) }.into_owned();
            map.insert(key, val);
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_array_push(
    arr_node: *mut PlistNode,
    elem_owned: *mut PlistNode,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if elem_owned.is_null() {
            return;
        }
        let elem = unsafe { *Box::from_raw(elem_owned) };
        if arr_node.is_null() {
            return;
        }
        if let PlistNode::Array(arr) = unsafe { &mut *arr_node } {
            arr.push(elem);
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_serialize_xml(
    root_dict_node: *const PlistNode,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if root_dict_node.is_null() {
            return;
        }
        if let PlistNode::Dict(map) = unsafe { &*root_dict_node } {
            let xml = serialize_lockdown_xml_plist(map);
            if let Some(cb) = sink {
                unsafe { cb(cb_ctx, xml.as_ptr(), xml.len()) };
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_frame_packet(
    root_dict_node: *const PlistNode,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if root_dict_node.is_null() {
            return;
        }
        if let PlistNode::Dict(map) = unsafe { &*root_dict_node } {
            let pkt = frame_lockdown_packet(map);
            if let Some(cb) = sink {
                unsafe { cb(cb_ctx, pkt.as_ptr(), pkt.len()) };
            }
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_parse_xml(
    xml_ptr: *const u8,
    xml_len: usize,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        let xml = unsafe { str_from_raw(xml_ptr, xml_len) };
        match parse_lockdown_xml_plist(&xml) {
            Ok(dict) => Box::into_raw(Box::new(PlistNode::Dict(dict))),
            Err(msg) => {
                write_error_buf(err_buf, err_buf_cap, &msg);
                std::ptr::null_mut()
            }
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_try_pop_packet(
    rx_ptr: *const u8,
    rx_len: usize,
    out_consumed: *mut usize,
    out_clear_all: *mut u8,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> *mut PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        if !out_consumed.is_null() {
            unsafe { *out_consumed = 0 };
        }
        if !out_clear_all.is_null() {
            unsafe { *out_clear_all = 0 };
        }
        let rx = unsafe { slice_from_raw(rx_ptr, rx_len) };
        match try_pop_lockdown_packet(rx) {
            PopLockdownOutcome::Incomplete => std::ptr::null_mut(),
            PopLockdownOutcome::Parsed { consumed, dict } => {
                if !out_consumed.is_null() {
                    unsafe { *out_consumed = consumed };
                }
                Box::into_raw(Box::new(PlistNode::Dict(dict)))
            }
            PopLockdownOutcome::Error {
                consumed,
                clear_all,
                error,
            } => {
                if !out_consumed.is_null() {
                    unsafe { *out_consumed = consumed };
                }
                if !out_clear_all.is_null() {
                    unsafe { *out_clear_all = u8::from(clear_all) };
                }
                write_error_buf(err_buf, err_buf_cap, &error);
                std::ptr::null_mut()
            }
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

/// 0=None, 1=Bool, 2=Int, 3=String, 4=Data, 5=Dict, 6=Array
#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_kind(node: *const PlistNode) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        match unsafe { &*node } {
            PlistNode::None => 0,
            PlistNode::Bool(_) => 1,
            PlistNode::Int(_) => 2,
            PlistNode::String(_) => 3,
            PlistNode::Data(_) => 4,
            PlistNode::Dict(_) => 5,
            PlistNode::Array(_) => 6,
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_as_bool(node: *const PlistNode) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        match unsafe { &*node } {
            PlistNode::Bool(b) => u8::from(*b),
            _ => 0,
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_as_int(node: *const PlistNode) -> i64 {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        match unsafe { &*node } {
            PlistNode::Int(v) => *v,
            _ => 0,
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_node_as_bytes(
    node: *const PlistNode,
    out_ptr: *mut *const u8,
    out_len: *mut usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return;
        }
        let (ptr, len) = match unsafe { &*node } {
            PlistNode::String(s) => (s.as_ptr(), s.len()),
            PlistNode::Data(d) => (d.as_ptr(), d.len()),
            _ => (std::ptr::null(), 0),
        };
        if !out_ptr.is_null() {
            unsafe { *out_ptr = ptr };
        }
        if !out_len.is_null() {
            unsafe { *out_len = len };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_dict_len(node: *const PlistNode) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        match unsafe { &*node } {
            PlistNode::Dict(m) => m.len(),
            _ => 0,
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_dict_entry_at(
    node: *const PlistNode,
    idx: usize,
    out_key_ptr: *mut *const u8,
    out_key_len: *mut usize,
    out_val_ref: *mut *const PlistNode,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        let PlistNode::Dict(m) = (unsafe { &*node }) else {
            return 0;
        };
        let Some((k, v)) = m.iter().nth(idx) else {
            return 0;
        };
        if !out_key_ptr.is_null() {
            unsafe { *out_key_ptr = k.as_ptr() };
        }
        if !out_key_len.is_null() {
            unsafe { *out_key_len = k.len() };
        }
        if !out_val_ref.is_null() {
            unsafe { *out_val_ref = v as *const PlistNode };
        }
        1
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_array_len(node: *const PlistNode) -> usize {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return 0;
        }
        match unsafe { &*node } {
            PlistNode::Array(a) => a.len(),
            _ => 0,
        }
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_plist_array_elem_at(
    node: *const PlistNode,
    idx: usize,
) -> *const PlistNode {
    catch_unwind(AssertUnwindSafe(|| {
        if node.is_null() {
            return std::ptr::null();
        }
        let PlistNode::Array(a) = (unsafe { &*node }) else {
            return std::ptr::null();
        };
        match a.get(idx) {
            Some(v) => v as *const PlistNode,
            None => std::ptr::null(),
        }
    }))
    .unwrap_or(std::ptr::null())
}

// ============================================================================
// Updater SemVer & GitHub Releases JSON FFI
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_parse_semver(
    str_ptr: *const u8,
    str_len: usize,
    out_sv: *mut SemVer,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if out_sv.is_null() {
            return;
        }
        let s = unsafe { str_from_raw(str_ptr, str_len) };
        unsafe { *out_sv = parse_semver(&s) };
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_compare_semver(a: *const SemVer, b: *const SemVer) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        if a.is_null() || b.is_null() {
            return 0;
        }
        compare_semver(unsafe { &*a }, unsafe { &*b })
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_is_remote_newer(
    cur_ptr: *const u8,
    cur_len: usize,
    rem_ptr: *const u8,
    rem_len: usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let cur = unsafe { str_from_raw(cur_ptr, cur_len) };
        let rem = unsafe { str_from_raw(rem_ptr, rem_len) };
        u8::from(is_remote_version_newer(&cur, &rem))
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_parse_release_json(
    json_ptr: *const u8,
    json_len: usize,
    err_buf: *mut u8,
    err_buf_cap: usize,
) -> *mut GitHubReleaseInfo {
    catch_unwind(AssertUnwindSafe(|| {
        let json = unsafe { str_from_raw(json_ptr, json_len) };
        match parse_github_release_json(&json) {
            Ok(info) => Box::into_raw(Box::new(info)),
            Err(msg) => {
                write_error_buf(err_buf, err_buf_cap, &msg);
                std::ptr::null_mut()
            }
        }
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_release_free(ptr: *mut GitHubReleaseInfo) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ptr.is_null() {
            unsafe { drop(Box::from_raw(ptr)) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_release_get_meta(
    ptr: *const GitHubReleaseInfo,
    out_tag_ptr: *mut *const u8,
    out_tag_len: *mut usize,
    out_title_ptr: *mut *const u8,
    out_title_len: *mut usize,
    out_html_ptr: *mut *const u8,
    out_html_len: *mut usize,
    out_pub_ptr: *mut *const u8,
    out_pub_len: *mut usize,
    out_body_ptr: *mut *const u8,
    out_body_len: *mut usize,
    out_draft: *mut u8,
    out_prerelease: *mut u8,
    out_asset_count: *mut usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let info = unsafe { &*ptr };
        if !out_tag_ptr.is_null() {
            unsafe { *out_tag_ptr = info.tag_name.as_ptr() };
        }
        if !out_tag_len.is_null() {
            unsafe { *out_tag_len = info.tag_name.len() };
        }
        if !out_title_ptr.is_null() {
            unsafe { *out_title_ptr = info.title.as_ptr() };
        }
        if !out_title_len.is_null() {
            unsafe { *out_title_len = info.title.len() };
        }
        if !out_html_ptr.is_null() {
            unsafe { *out_html_ptr = info.html_url.as_ptr() };
        }
        if !out_html_len.is_null() {
            unsafe { *out_html_len = info.html_url.len() };
        }
        if !out_pub_ptr.is_null() {
            unsafe { *out_pub_ptr = info.published_at.as_ptr() };
        }
        if !out_pub_len.is_null() {
            unsafe { *out_pub_len = info.published_at.len() };
        }
        if !out_body_ptr.is_null() {
            unsafe { *out_body_ptr = info.body_markdown.as_ptr() };
        }
        if !out_body_len.is_null() {
            unsafe { *out_body_len = info.body_markdown.len() };
        }
        if !out_draft.is_null() {
            unsafe { *out_draft = u8::from(info.draft) };
        }
        if !out_prerelease.is_null() {
            unsafe { *out_prerelease = u8::from(info.prerelease) };
        }
        if !out_asset_count.is_null() {
            unsafe { *out_asset_count = info.assets.len() };
        }
    }));
}

/// `selector`: `-2` = `setup_exe`, `-1` = `portable_zip`, `>= 0` = `assets[selector]`
#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_upd_release_get_asset(
    ptr: *const GitHubReleaseInfo,
    selector: i32,
    out_name_ptr: *mut *const u8,
    out_name_len: *mut usize,
    out_url_ptr: *mut *const u8,
    out_url_len: *mut usize,
    out_size: *mut u64,
    out_sha_ptr: *mut *const u8,
    out_sha_len: *mut usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return 0;
        }
        let info = unsafe { &*ptr };
        let asset = match selector {
            -2 => Some(&info.setup_exe),
            -1 => Some(&info.portable_zip),
            i if i >= 0 => info.assets.get(i as usize),
            _ => None,
        };
        let Some(a) = asset else {
            return 0;
        };
        if !out_name_ptr.is_null() {
            unsafe { *out_name_ptr = a.name.as_ptr() };
        }
        if !out_name_len.is_null() {
            unsafe { *out_name_len = a.name.len() };
        }
        if !out_url_ptr.is_null() {
            unsafe { *out_url_ptr = a.browser_download_url.as_ptr() };
        }
        if !out_url_len.is_null() {
            unsafe { *out_url_len = a.browser_download_url.len() };
        }
        if !out_size.is_null() {
            unsafe { *out_size = a.size_bytes };
        }
        if !out_sha_ptr.is_null() {
            unsafe { *out_sha_ptr = a.sha256_hex.as_ptr() };
        }
        if !out_sha_len.is_null() {
            unsafe { *out_sha_len = a.sha256_hex.len() };
        }
        1
    }))
    .unwrap_or(0)
}

// ============================================================================
// Diagnostics FFI
// ============================================================================

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_parse_code_token(tok_ptr: *const u8, tok_len: usize) -> u16 {
    catch_unwind(AssertUnwindSafe(|| {
        let tok = unsafe { str_from_raw(tok_ptr, tok_len) };
        parse_diag_code_token(&tok)
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_classify_error(err_ptr: *const u8, err_len: usize) -> u16 {
    catch_unwind(AssertUnwindSafe(|| {
        let raw = unsafe { str_from_raw(err_ptr, err_len) };
        classify_usb_or_transport_error(&raw)
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_format_host_line(
    code: u16,
    sev: u8,
    detail_ptr: *const u8,
    detail_len: usize,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let detail = unsafe { str_from_raw(detail_ptr, detail_len) };
        let line = format_host_diag_line(code, sev, &detail);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, line.as_ptr(), line.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_parse_host_line(
    line_ptr: *const u8,
    line_len: usize,
    out_code: *mut u16,
    out_sev: *mut u8,
    cb_ctx: *mut c_void,
    detail_sink: BytesSinkCallback,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        let line = unsafe { str_from_raw(line_ptr, line_len) };
        let Some((code, sev, detail)) = parse_host_diag_line(&line) else {
            return 0;
        };
        if !out_code.is_null() {
            unsafe { *out_code = code };
        }
        if !out_sev.is_null() {
            unsafe { *out_sev = sev };
        }
        if let Some(cb) = detail_sink {
            unsafe { cb(cb_ctx, detail.as_ptr(), detail.len()) };
        }
        1
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_format_stage_line(
    stage_num: u8,
    state: u8,
    detail_ptr: *const u8,
    detail_len: usize,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let detail = unsafe { str_from_raw(detail_ptr, detail_len) };
        let line = format_host_stage_line(stage_num, state, &detail);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, line.as_ptr(), line.len()) };
        }
    }));
}

#[no_mangle]
pub extern "C" fn tjcap_rs_diag_trace_new() -> *mut PipelineTraceAnalysis {
    catch_unwind(AssertUnwindSafe(|| {
        Box::into_raw(Box::new(PipelineTraceAnalysis::default()))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_analyze_trace(
    log_ptr: *const u8,
    log_len: usize,
) -> *mut PipelineTraceAnalysis {
    catch_unwind(AssertUnwindSafe(|| {
        let log = unsafe { str_from_raw(log_ptr, log_len) };
        Box::into_raw(Box::new(analyze_log_into_pipeline_trace(&log)))
    }))
    .unwrap_or(std::ptr::null_mut())
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_trace_free(ptr: *mut PipelineTraceAnalysis) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if !ptr.is_null() {
            unsafe { drop(Box::from_raw(ptr)) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_trace_get_summary(
    ptr: *const PipelineTraceAnalysis,
    out_has_session: *mut u8,
    out_failed: *mut i32,
    out_waiting: *mut i32,
    out_last_passed: *mut i32,
    out_attempts: *mut i32,
    out_prior_failed: *mut i32,
    out_prior_furthest: *mut i32,
    out_prior_detail_ptr: *mut *const u8,
    out_prior_detail_len: *mut usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let tr = unsafe { &*ptr };
        if !out_has_session.is_null() {
            unsafe { *out_has_session = u8::from(tr.has_session) };
        }
        if !out_failed.is_null() {
            unsafe { *out_failed = tr.failed_stage };
        }
        if !out_waiting.is_null() {
            unsafe { *out_waiting = tr.waiting_stage };
        }
        if !out_last_passed.is_null() {
            unsafe { *out_last_passed = tr.last_passed_stage };
        }
        if !out_attempts.is_null() {
            unsafe { *out_attempts = tr.attempt_count };
        }
        if !out_prior_failed.is_null() {
            unsafe { *out_prior_failed = tr.prior_failed_stage };
        }
        if !out_prior_furthest.is_null() {
            unsafe { *out_prior_furthest = tr.prior_furthest_stage };
        }
        if !out_prior_detail_ptr.is_null() {
            unsafe { *out_prior_detail_ptr = tr.prior_fail_detail_utf8.as_ptr() };
        }
        if !out_prior_detail_len.is_null() {
            unsafe { *out_prior_detail_len = tr.prior_fail_detail_utf8.len() };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_trace_get_stage(
    ptr: *const PipelineTraceAnalysis,
    idx: usize,
    out_stage_num: *mut u8,
    out_state: *mut u8,
    out_detail_ptr: *mut *const u8,
    out_detail_len: *mut usize,
) -> u8 {
    catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() || idx >= PIPELINE_STAGE_COUNT {
            return 0;
        }
        let slot = unsafe { &(&*ptr).stages[idx] };
        if !out_stage_num.is_null() {
            unsafe { *out_stage_num = slot.stage_num };
        }
        if !out_state.is_null() {
            unsafe { *out_state = slot.state };
        }
        if !out_detail_ptr.is_null() {
            unsafe { *out_detail_ptr = slot.detail_utf8.as_ptr() };
        }
        if !out_detail_len.is_null() {
            unsafe { *out_detail_len = slot.detail_utf8.len() };
        }
        1
    }))
    .unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_trace_set_summary(
    ptr: *mut PipelineTraceAnalysis,
    has_session: u8,
    failed: i32,
    waiting: i32,
    last_passed: i32,
    attempts: i32,
    prior_failed: i32,
    prior_furthest: i32,
    prior_detail_ptr: *const u8,
    prior_detail_len: usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let tr = unsafe { &mut *ptr };
        tr.has_session = has_session != 0;
        tr.failed_stage = failed;
        tr.waiting_stage = waiting;
        tr.last_passed_stage = last_passed;
        tr.attempt_count = attempts;
        tr.prior_failed_stage = prior_failed;
        tr.prior_furthest_stage = prior_furthest;
        tr.prior_fail_detail_utf8 =
            unsafe { str_from_raw(prior_detail_ptr, prior_detail_len) }.into_owned();
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_trace_set_stage(
    ptr: *mut PipelineTraceAnalysis,
    idx: usize,
    stage_num: u8,
    state: u8,
    detail_ptr: *const u8,
    detail_len: usize,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() || idx >= PIPELINE_STAGE_COUNT {
            return;
        }
        let slot = unsafe { &mut (&mut *ptr).stages[idx] };
        slot.stage_num = stage_num;
        slot.state = state;
        slot.detail_utf8 = unsafe { str_from_raw(detail_ptr, detail_len) }.into_owned();
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_format_trace_report(
    ptr: *const PipelineTraceAnalysis,
    is_en: u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        if ptr.is_null() {
            return;
        }
        let tr = unsafe { &*ptr };
        let report = format_pipeline_trace_report(tr, is_en != 0);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, report.as_ptr(), report.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_describe_exit_code(
    exit_code: u32,
    is_en: u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let s = describe_process_exit_code(exit_code, is_en != 0);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, s.as_ptr(), s.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_redact_text(
    raw_ptr: *const u8,
    raw_len: usize,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let raw = unsafe { str_from_raw(raw_ptr, raw_len) };
        let redacted = redact_sensitive_report_text(&raw);
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, redacted.as_ptr(), redacted.len()) };
        }
    }));
}

#[no_mangle]
pub unsafe extern "C" fn tjcap_rs_diag_build_issue_url(
    owner_ptr: *const u8,
    owner_len: usize,
    repo_ptr: *const u8,
    repo_len: usize,
    ver_ptr: *const u8,
    ver_len: usize,
    primary_code: u16,
    code_str_ptr: *const u8,
    code_str_len: usize,
    title_ptr: *const u8,
    title_len: usize,
    summary_ptr: *const u8,
    summary_len: usize,
    is_en: u8,
    cb_ctx: *mut c_void,
    sink: BytesSinkCallback,
) {
    let _ = catch_unwind(AssertUnwindSafe(|| {
        let owner = unsafe { str_from_raw(owner_ptr, owner_len) };
        let repo = unsafe { str_from_raw(repo_ptr, repo_len) };
        let ver = unsafe { str_from_raw(ver_ptr, ver_len) };
        let code_str = unsafe { str_from_raw(code_str_ptr, code_str_len) };
        let title = unsafe { str_from_raw(title_ptr, title_len) };
        let summary = unsafe { str_from_raw(summary_ptr, summary_len) };
        let url = build_github_new_issue_url(
            &owner,
            &repo,
            &ver,
            primary_code,
            &code_str,
            &title,
            &summary,
            is_en != 0,
        );
        if let Some(cb) = sink {
            unsafe { cb(cb_ctx, url.as_ptr(), url.len()) };
        }
    }));
}

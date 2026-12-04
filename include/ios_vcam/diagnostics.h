#pragma once

#include "ios_vcam/app_lang.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace ios_vcam {

enum class DiagSeverity : uint8_t {
    Info = 0,
    Warning = 1,
    Error = 2,
    Critical = 3,
};

enum class DiagCode : uint16_t {
    None = 0,

    // E1xx: System Environment & Core Files
    E101_MissingCoreFiles           = 101,
    E102_MissingAppleService        = 102,
    E103_MissingMediaFoundation     = 103,
    E104_DshowNotRegistered         = 104,
    E105_AdbDaemonStartFailed       = 105,

    // E2xx: USB Driver, Filter, ADB & Interface Access
    E201_ZadigDriverConflict        = 201,
    E202_UpperFilterMissing         = 202,
    E203_UsbOpenAccessDenied        = 203,
    E204_UsbInterfaceBusy           = 204,
    E205_UsbDriverBlockedOrCodeError = 205,
    E206_AndroidUsbDebugMissing     = 206,
    E207_AdbVersionConflict         = 207,
    E208_AdbTunnelForwardFailed     = 208,
    E209_AndroidDeviceOffline       = 209,

    // E3xx: iOS/Android Pairing, Trust, Handshake & USB Cable I/O
    E301_IosNotTrustedOrLocked      = 301,
    E302_SetConfigFailed            = 302,
    E303_HandshakeNoFrames          = 303,
    E304_UsbTransferIoDrop          = 304,
    E305_AndroidUsbDebugUnauthorized = 305,
    E306_AndroidAgentStartFailed    = 306,

    // E4xx: H.264 Video Decoder & GPU Hardware Acceleration
    E401_DecoderInitFailed          = 401,
    E402_GpuFallbackToSoftware      = 402,
    E403_HighDecodeLatency          = 403,

    // E5xx: Audio Routing, Shared Memory & Host Process Crash
    E501_AudioEndpointLost          = 501,
    E502_SharedMemInitFailed        = 502,
    E503_HostUnexpectedExit         = 503,
    E504_DeviceAudioUnsupported     = 504,
};

struct DiagCodeSpec {
    DiagCode code = DiagCode::None;
    DiagSeverity default_severity = DiagSeverity::Error;
    const char* code_str = "TJCAP-E000";
    const char* title_utf8 = "";
    const char* cause_utf8 = "";
    const char* fix_steps_utf8 = "";
    bool can_auto_repair_driver = false;
};

struct ParsedDiagEvent {
    DiagCode code = DiagCode::None;
    DiagSeverity severity = DiagSeverity::Error;
    std::string detail_utf8;
};

// Looks up localized (Traditional Chinese / English) root-cause & step-by-step fix specification for any DiagCode
const DiagCodeSpec& LookupDiagSpec(DiagCode code, AppLanguage lang = AppLanguage::ZhTW);

// Parses numeric code string such as "E301", "TJCAP-E301", or legacy "JCAST-E301" into DiagCode
DiagCode ParseDiagCodeToken(std::string_view token);

// Classifies raw libusb / transport error messages into a structured DiagCode
DiagCode ClassifyUsbOrTransportError(std::string_view raw_err);

// Formats a structured host diagnostic stdout line: "[TJCAP-DIAG|E301|WARN] <detail>"
std::string FormatHostDiagLine(DiagCode code, DiagSeverity sev, std::string_view detail_utf8);

// Parses a line emitted by FormatHostDiagLine (accepts "[TJCAP-DIAG|" and legacy "[JCAST-DIAG|")
bool ParseHostDiagLine(std::string_view line_utf8, ParsedDiagEvent& out_event);

inline constexpr size_t kPipelineStageCount = 12U;

enum class StageTraceState : uint8_t {
    NotReached = 0,
    Waiting = 1,
    Passed = 2,
    Skipped = 3,
    Failed = 4,
};

struct StageTraceEntry {
    uint8_t stage_num = 0;  // 1..12
    StageTraceState state = StageTraceState::NotReached;
    std::string detail_utf8;
};

struct PipelineTraceAnalysis {
    bool has_session = false;
    int failed_stage = 0;       // 1..12 if any stage explicitly failed, else 0
    int waiting_stage = 0;      // 1..12 if currently waiting/stalled on a stage, else 0
    int last_passed_stage = 0;  // highest stage (1..12) that reached Passed/Skipped
    int attempt_count = 0;      // number of S01.. connection attempts observed in this capture session
    int prior_failed_stage = 0; // failure stage of the most recent previous attempt (0 = none)
    int prior_furthest_stage = 0;  // furthest stage reached by the most recent previous attempt
    std::string prior_fail_detail_utf8;
    StageTraceEntry stages[kPipelineStageCount]{};
};

// Formats a structured stage milestone line: "[Stage S04|PASS] <detail>"
std::string FormatHostStageLine(uint8_t stage_num, StageTraceState state, std::string_view detail_utf8);

// Parses the latest capture session in a host/GUI log buffer into a 12-stage S01..S12 trace
PipelineTraceAnalysis AnalyzeLogIntoPipelineTrace(std::string_view log_utf8);

// Formats the 12-stage checklist & bottleneck pinpoint block for the diagnostic report
std::string FormatPipelineTraceReport(const PipelineTraceAnalysis& trace, AppLanguage lang = AppLanguage::ZhTW);

// Translates a Windows process exit code (e.g. 0xC0000005, 0xC0000135) into a localized explanation
std::string DescribeProcessExitCode(uint32_t exit_code, AppLanguage lang = AppLanguage::ZhTW);

// Privacy-safe redaction: masks Windows/Unix home directory usernames and iOS device serial/UDID strings
std::string RedactSensitiveReportText(std::string_view raw_utf8);

// Builds a safe RFC 3986 percent-encoded GitHub New Issue URL pre-filled with version & error summary
std::string BuildGitHubNewIssueUrl(
    std::string_view owner,
    std::string_view repo,
    std::string_view app_version,
    DiagCode primary_code,
    std::string_view short_summary_utf8,
    AppLanguage lang = AppLanguage::ZhTW);

}  // namespace ios_vcam

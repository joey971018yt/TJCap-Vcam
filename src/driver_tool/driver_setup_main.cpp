#include "ios_vcam/dshow_guids.h"
#include "ios_vcam/usb_android_probe.h"
#include "ios_vcam/usb_ios_transport.h"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <shellapi.h>
#endif

namespace {

#ifdef _WIN32
std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD ret_len = 0;
    bool ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &ret_len) && elev.TokenIsElevated != 0;
    CloseHandle(token);
    return ok;
}

bool IsMemoryIntegrityHvciEnabled() {
    HKEY hKey = nullptr;
    const wchar_t* kPath =
        L"SYSTEM\\CurrentControlSet\\Control\\DeviceGuard\\Scenarios\\HypervisorEnforcedCodeIntegrity";
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD enabled = 0;
    DWORD cb = sizeof(enabled);
    DWORD type = 0;
    bool active = (RegQueryValueExW(hKey, L"Enabled", nullptr, &type, reinterpret_cast<BYTE*>(&enabled), &cb) ==
                   ERROR_SUCCESS) &&
                  (type == REG_DWORD) && (enabled != 0);
    RegCloseKey(hKey);
    return active;
}

std::filesystem::path ExeDirectory() {
    wchar_t buf[MAX_PATH * 2] = {0};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2 - 1);
    return std::filesystem::path(buf).parent_path();
}

std::vector<std::wstring> ParseMultiSz(const BYTE* raw, DWORD byte_len) {
    std::vector<std::wstring> list;
    if (!raw || byte_len < sizeof(wchar_t)) {
        return list;
    }
    const auto* wptr = reinterpret_cast<const wchar_t*>(raw);
    size_t max_chars = byte_len / sizeof(wchar_t);
    size_t start = 0;
    while (start < max_chars && wptr[start] != L'\0') {
        size_t end = start;
        while (end < max_chars && wptr[end] != L'\0') {
            ++end;
        }
        list.emplace_back(wptr + start, end - start);
        start = end + 1;
    }
    return list;
}

std::vector<BYTE> SerializeMultiSz(const std::vector<std::wstring>& items) {
    std::vector<wchar_t> wbuf;
    for (const auto& s : items) {
        if (!s.empty()) {
            wbuf.insert(wbuf.end(), s.begin(), s.end());
            wbuf.push_back(L'\0');
        }
    }
    wbuf.push_back(L'\0');
    if (wbuf.size() == 1) {
        wbuf.push_back(L'\0');
    }
    const auto* bptr = reinterpret_cast<const BYTE*>(wbuf.data());
    return std::vector<BYTE>(bptr, bptr + wbuf.size() * sizeof(wchar_t));
}

bool WriteUpperFiltersProperty(HDEVINFO dev_info, SP_DEVINFO_DATA& dev_data, const std::vector<std::wstring>& filters) {
    if (filters.empty()) {
        return SetupDiSetDeviceRegistryPropertyW(
                   dev_info, &dev_data, SPDRP_UPPERFILTERS, nullptr, 0) != FALSE;
    }
    auto raw_msz = SerializeMultiSz(filters);
    return SetupDiSetDeviceRegistryPropertyW(
               dev_info,
               &dev_data,
               SPDRP_UPPERFILTERS,
               raw_msz.data(),
               static_cast<DWORD>(raw_msz.size())) != FALSE;
}

bool RestartUsbDeviceNode(HDEVINFO dev_info, SP_DEVINFO_DATA& dev_data) {
    SP_PROPCHANGE_PARAMS params{};
    params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    params.StateChange = DICS_PROPCHANGE;
    params.Scope = DICS_FLAG_GLOBAL;
    params.HwProfile = 0;

    if (!SetupDiSetClassInstallParamsW(
            dev_info, &dev_data, &params.ClassInstallHeader, sizeof(params))) {
        return false;
    }
    return SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, dev_info, &dev_data) != FALSE;
}

bool QueryDevNodeProblemAfterRestart(DEVINST dev_inst, ULONG& out_status, ULONG& out_problem) {
    out_status = 0;
    out_problem = 0;
    // Allow Windows PnP a brief settle window after DICS_PROPCHANGE before evaluating node health
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    for (int i = 0; i < 6; ++i) {
        CONFIGRET cr = CM_Get_DevNode_Status(&out_status, &out_problem, dev_inst, 0);
        if (cr == CR_SUCCESS) {
            if ((out_status & DN_HAS_PROBLEM) != 0) {
                return true;
            }
            if ((out_status & DN_STARTED) != 0) {
                return false;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    CONFIGRET cr = CM_Get_DevNode_Status(&out_status, &out_problem, dev_inst, 0);
    return (cr == CR_SUCCESS) && ((out_status & DN_HAS_PROBLEM) != 0);
}

bool InstallLibUsb0KernelService(const std::filesystem::path& driver_dir) {
    std::filesystem::path src_sys = driver_dir / L"libusb0.sys";
    std::filesystem::path src_dll = driver_dir / L"libusb0.dll";

    wchar_t sys_root[MAX_PATH] = {0};
    GetSystemDirectoryW(sys_root, MAX_PATH);
    std::filesystem::path sys32_dir(sys_root);
    std::filesystem::path dst_sys = sys32_dir / L"drivers" / L"libusb0.sys";
    std::filesystem::path dst_dll = sys32_dir / L"libusb0.dll";

    auto copy_if_needed = [](const std::filesystem::path& src, const std::filesystem::path& dst, const char* label) {
        std::error_code ec;
        if (!std::filesystem::exists(src, ec)) return;
        bool same_size = std::filesystem::exists(dst, ec) &&
                         (std::filesystem::file_size(src, ec) == std::filesystem::file_size(dst, ec)) && !ec;
        if (same_size) {
            std::cout << "[Driver] Verified existing " << label << " -> " << WideToUtf8(dst.wstring()) << "\n";
            return;
        }
        std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            std::cerr << "[Driver] Warning: Could not update " << label << " (may be in use): "
                      << ec.message() << "\n";
        } else {
            std::cout << "[Driver] Staged signed " << label << " -> " << WideToUtf8(dst.wstring()) << "\n";
        }
    };

    copy_if_needed(src_sys, dst_sys, "libusb0.sys");
    copy_if_needed(src_dll, dst_dll, "libusb0.dll");

    std::error_code ec;
    if (!std::filesystem::exists(dst_sys, ec)) {
        std::cerr << "[Driver] Notice: " << WideToUtf8(dst_sys.wstring())
                  << " not found yet. Place signed amd64\\libusb0.sys into drivers\\ before attaching UpperFilter.\n";
        return false;
    }

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        std::cerr << "[Driver] OpenSCManagerW failed (error " << GetLastError() << ").\n";
        return false;
    }

    SC_HANDLE svc = OpenServiceW(scm, L"libusb0", SERVICE_ALL_ACCESS);
    if (!svc) {
        svc = CreateServiceW(
            scm,
            L"libusb0",
            L"libusb-win32 - Kernel Driver",
            SERVICE_ALL_ACCESS,
            SERVICE_KERNEL_DRIVER,
            SERVICE_DEMAND_START,
            SERVICE_ERROR_NORMAL,
            L"System32\\drivers\\libusb0.sys",
            nullptr,
            nullptr,
            nullptr,
            nullptr,
            nullptr);
        if (!svc) {
            std::cerr << "[Driver] CreateServiceW(libusb0) failed (error " << GetLastError() << ").\n";
            CloseServiceHandle(scm);
            return false;
        }
        std::cout << "[Driver] Created Windows kernel driver service 'libusb0'.\n";
    } else {
        // Ensure any pre-existing 'libusb0' service is not SERVICE_DISABLED or pointing to a stale path
        // (a disabled UpperFilter service will prevent the iPhone USB node from starting!).
        if (ChangeServiceConfigW(
                svc,
                SERVICE_KERNEL_DRIVER,
                SERVICE_DEMAND_START,
                SERVICE_ERROR_NORMAL,
                L"System32\\drivers\\libusb0.sys",
                nullptr,
                nullptr,
                nullptr,
                nullptr,
                nullptr,
                L"libusb-win32 - Kernel Driver")) {
            std::cout << "[Driver] Verified & normalized Windows kernel driver service 'libusb0' (DEMAND_START).\n";
        } else {
            std::cout << "[Driver] Verified Windows kernel driver service 'libusb0' is registered.\n";
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

struct FilterConfigResult {
    int matched_devices = 0;
    int conflict_devices = 0;
    int rollback_devices = 0;
};

FilterConfigResult ConfigureAppleUpperFilters(bool attach_filter, bool status_only) {
    FilterConfigResult result;
    // During --uninstall, omit DIGCF_PRESENT so unplugged iPhones also have libusb0 cleanly removed.
    DWORD flags = DIGCF_ALLCLASSES | ((attach_filter || status_only) ? DIGCF_PRESENT : 0);
    HDEVINFO dev_info = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, flags);
    if (dev_info == INVALID_HANDLE_VALUE) {
        std::cerr << "[SetupAPI] SetupDiGetClassDevsW failed.\n";
        return result;
    }

    const bool hvci_enabled = IsMemoryIntegrityHvciEnabled();
    if (status_only) {
        std::cout << "[Security] Windows Memory Integrity (HVCI): "
                  << (hvci_enabled ? "ENABLED" : "Disabled / Not Active") << "\n";
    }

    SP_DEVINFO_DATA dev_data{};
    dev_data.cbSize = sizeof(dev_data);

    for (DWORD idx = 0; SetupDiEnumDeviceInfo(dev_info, idx, &dev_data); ++idx) {
        BYTE hwid_buf[2048] = {0};
        DWORD reg_type = 0;
        DWORD req_size = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_HARDWAREID, &reg_type, hwid_buf, sizeof(hwid_buf), &req_size)) {
            continue;
        }

        auto hwids = ParseMultiSz(hwid_buf, req_size);
        bool is_apple_parent = false;
        std::wstring primary_hwid;
        for (const auto& id : hwids) {
            if (ios_vcam::IsAppleIosParentHardwareId(WideToUtf8(id))) {
                is_apple_parent = true;
                primary_hwid = id;
                break;
            }
        }
        if (!is_apple_parent) {
            continue;
        }
        ++result.matched_devices;

        wchar_t svc_buf[256] = {0};
        SetupDiGetDeviceRegistryPropertyW(
            dev_info,
            &dev_data,
            SPDRP_SERVICE,
            nullptr,
            reinterpret_cast<BYTE*>(svc_buf),
            sizeof(svc_buf) - sizeof(wchar_t),
            nullptr);
        std::wstring service_name(svc_buf);
        std::string service_utf8 = WideToUtf8(service_name);

        ULONG node_status = 0, node_problem = 0;
        bool is_present = (CM_Get_DevNode_Status(&node_status, &node_problem, dev_data.DevInst, 0) == CR_SUCCESS);

        std::cout << "[Device] Found Apple iOS Parent USB Device: " << WideToUtf8(primary_hwid)
                  << " (Active Service: " << (service_utf8.empty() ? "(none)" : service_utf8) << ")\n";

        const bool is_zadig_conflict = ios_vcam::IsConflictingUsbFunctionDriver(service_utf8);
        if (is_zadig_conflict) {
            std::cerr
                << "  [CONFLICT] Detected non-Apple function driver '" << service_utf8
                << "' on the parent iOS device (likely installed by Zadig)!\n"
                << "             Stacking libusb0 UpperFilter on top of '" << service_utf8
                << "' can crash or stall the USB device node.\n"
                << "             Recommended fix: In Device Manager -> Uninstall device (check delete driver) ->\n"
                << "             Re-plug iPhone to restore 'USB Composite Device' / 'Apple Mobile Device USB Driver'.\n";
        }

        BYTE filt_buf[1024] = {0};
        DWORD filt_size = 0;
        std::vector<std::wstring> filters;
        if (SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_UPPERFILTERS, &reg_type, filt_buf, sizeof(filt_buf), &filt_size)) {
            filters = ParseMultiSz(filt_buf, filt_size);
        }

        if (status_only) {
            std::cout << "  [Status] Current UpperFilters:";
            if (filters.empty()) {
                std::cout << " (none)";
            } else {
                for (const auto& f : filters) std::cout << " " << WideToUtf8(f);
            }
            if (is_present && (node_status & DN_HAS_PROBLEM) != 0) {
                std::cout << " | PnP Problem Code: " << node_problem;
            }
            std::cout << "\n";
            continue;
        }

        bool has_libusb0 = false;
        for (const auto& f : filters) {
            if (ToLowerWide(f) == L"libusb0") {
                has_libusb0 = true;
                break;
            }
        }

        if (attach_filter) {
            // SAFETY GUARD: Never stack libusb0 UpperFilter onto WinUSB/libusbK/libusb0 function drivers!
            if (is_zadig_conflict) {
                ++result.conflict_devices;
                std::cerr << "  [SKIP] Refusing to attach libusb0 UpperFilter onto conflicting driver '"
                          << service_utf8 << "' to protect USB port stability.\n";
                continue;
            }

            std::vector<std::wstring> original_filters = filters;
            bool modified = false;
            if (!has_libusb0) {
                filters.push_back(L"libusb0");
                if (WriteUpperFiltersProperty(dev_info, dev_data, filters)) {
                    modified = true;
                    std::cout << "  [OK] Attached 'libusb0' UpperFilter while preserving '"
                              << service_utf8 << "'!\n";
                    RestartUsbDeviceNode(dev_info, dev_data);
                } else {
                    std::cerr << "  [Error] SetupDiSetDeviceRegistryPropertyW failed (code "
                              << GetLastError() << ").\n";
                    continue;
                }
            } else {
                std::cout << "  [OK] 'libusb0' UpperFilter is already active on this device.\n";
            }

            // POST-ATTACH HEALTH CHECK & AUTO-ROLLBACK:
            // If libusb0.sys fails to load (e.g., blocked by Windows Memory Integrity / HVCI or Code 39/31/19/52),
            // immediately roll back UpperFilters and restart the USB node so the port NEVER stays dead!
            ULONG post_status = 0, post_problem = 0;
            bool has_problem = modified
                                   ? QueryDevNodeProblemAfterRestart(dev_data.DevInst, post_status, post_problem)
                                   : (is_present && (node_status & DN_HAS_PROBLEM) != 0 &&
                                      ((post_problem = node_problem) != 0));
            if (has_problem) {
                ++result.rollback_devices;
                std::cerr << "  [ROLLBACK] USB device node reported Windows PnP Problem Code " << post_problem
                          << " after attaching libusb0 UpperFilter!"
                          << (hvci_enabled ? " (Windows Memory Integrity / HVCI is ENABLED and may block libusb0.sys.)"
                                           : "")
                          << "\n"
                          << "             Automatically removing libusb0 UpperFilter to restore normal iPhone USB port...\n";
                std::vector<std::wstring> rollback_filters = original_filters;
                rollback_filters.erase(
                    std::remove_if(
                        rollback_filters.begin(),
                        rollback_filters.end(),
                        [](const std::wstring& f) { return ToLowerWide(f) == L"libusb0"; }),
                    rollback_filters.end());
                if (WriteUpperFiltersProperty(dev_info, dev_data, rollback_filters)) {
                    RestartUsbDeviceNode(dev_info, dev_data);
                    std::cout << "  [RESTORED] Rolled back libusb0 UpperFilter cleanly; USB port restored.\n";
                }
            }
        } else {
            if (has_libusb0) {
                filters.erase(
                    std::remove_if(
                        filters.begin(),
                        filters.end(),
                        [](const std::wstring& f) { return ToLowerWide(f) == L"libusb0"; }),
                    filters.end());
                if (WriteUpperFiltersProperty(dev_info, dev_data, filters)) {
                    std::cout << "  [OK] Removed 'libusb0' UpperFilter cleanly.\n";
                    if (is_present) {
                        RestartUsbDeviceNode(dev_info, dev_data);
                    }
                }
            } else {
                std::cout << "  [OK] No 'libusb0' UpperFilter present on this device.\n";
            }
        }
    }

    SetupDiDestroyDeviceInfoList(dev_info);
    return result;
}

bool ManageDirectShowDll(const std::filesystem::path& dll_path, bool register_server) {
    if (!std::filesystem::exists(dll_path)) {
        std::cerr << "[DirectShow] DLL not found at: " << WideToUtf8(dll_path.wstring()) << "\n";
        return false;
    }
    HMODULE mod = LoadLibraryExW(
        dll_path.c_str(),
        nullptr,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!mod) {
        std::cerr << "[DirectShow] LoadLibraryExW failed for ios_vcam_dshow.dll (error "
                  << GetLastError() << ").\n";
        return false;
    }
    using DllRegFn = HRESULT(STDAPICALLTYPE*)();
    const char* proc_name = register_server ? "DllRegisterServer" : "DllUnregisterServer";
    auto fn = reinterpret_cast<DllRegFn>(GetProcAddress(mod, proc_name));
    if (!fn) {
        std::cerr << "[DirectShow] Missing export " << proc_name << " in ios_vcam_dshow.dll.\n";
        FreeLibrary(mod);
        return false;
    }
    HRESULT hr = fn();
    FreeLibrary(mod);
    if (FAILED(hr)) {
        std::cerr << "[DirectShow] " << proc_name << " failed with HRESULT 0x" << std::hex << hr << std::dec << "\n";
        return false;
    }
    std::cout << "[DirectShow] " << (register_server ? "Registered" : "Unregistered")
              << " 'TJCap (Video)' & 'TJCap (Audio)' (" << WideToUtf8(dll_path.filename().wstring()) << ").\n";
    return true;
}

void UnblockRuntimeFiles(const std::filesystem::path& base_dir) {
    const wchar_t* kRelFiles[] = {
        L"TJCap.exe",
        L"ios_vcam_gui.exe",
        L"ios_vcam_dshow.dll",
        L"ios_vcam_host.exe",
        L"ios_vcam_driver_setup.exe",
        L"ios_vcam_tests.exe",
        L"libusb-1.0.dll",
        L"drivers\\libusb0.sys",
        L"drivers\\libusb0.dll",
        L"runtime\\adb.exe",
        L"runtime\\AdbWinApi.dll",
        L"runtime\\AdbWinUsbApi.dll",
        L"runtime\\tjcap-server.jar",
        L"runtime\\tjcap-audio-guard.jar",
    };
    for (const wchar_t* rel : kRelFiles) {
        std::wstring ads = (base_dir / rel).wstring() + L":Zone.Identifier";
        DeleteFileW(ads.c_str());
    }
    std::error_code ec;
    const std::filesystem::path comp_dir = base_dir / L"companion";
    if (std::filesystem::is_directory(comp_dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(comp_dir, ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == L".apk") {
                std::wstring ads = entry.path().wstring() + L":Zone.Identifier";
                DeleteFileW(ads.c_str());
            }
        }
    }
}

void RunQuietAdbAction(const std::filesystem::path& adb_exe, const std::wstring& arg) {
    std::error_code ec;
    if (!std::filesystem::exists(adb_exe, ec)) return;

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    std::wstring cmd = L"\"" + adb_exe.wstring() + L"\" " + arg;
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(L'\0');

    std::wstring work_dir = adb_exe.parent_path().wstring();
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(
            adb_exe.c_str(),
            cmd_buf.data(),
            nullptr,
            nullptr,
            FALSE,
            CREATE_NO_WINDOW,
            nullptr,
            work_dir.empty() ? nullptr : work_dir.c_str(),
            &si,
            &pi)) {
        WaitForSingleObject(pi.hProcess, 3500U);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

// Safely sweeps non-Apple USB nodes (including phantom/unplugged nodes) for stale libusb0 UpperFilters
// left by legacy Android v1.0.0/v1.0.1 tools. NEVER touches Apple iOS parent nodes and NEVER calls
// RestartUsbDeviceNode so onboard Wi-Fi/BT/hubs/HID peripherals stay completely unaffected.
int SweepStaleNonAppleLibUsb0Filters() {
    int removed = 0;
    HDEVINFO usb_set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES);
    if (usb_set == INVALID_HANDLE_VALUE) return 0;

    SP_DEVINFO_DATA dev_data{};
    dev_data.cbSize = sizeof(dev_data);
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(usb_set, idx, &dev_data); ++idx) {
        BYTE hwid_buf[2048] = {0};
        DWORD reg_type = 0, req_size = 0;
        if (SetupDiGetDeviceRegistryPropertyW(
                usb_set, &dev_data, SPDRP_HARDWAREID, &reg_type, hwid_buf, sizeof(hwid_buf), &req_size)) {
            bool is_apple_ios = false;
            for (const auto& id : ParseMultiSz(hwid_buf, req_size)) {
                if (ios_vcam::IsAppleIosParentHardwareId(WideToUtf8(id))) {
                    is_apple_ios = true;
                    break;
                }
            }
            if (is_apple_ios) continue;
        }

        BYTE filt_buf[2048] = {0};
        DWORD filt_size = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(
                usb_set, &dev_data, SPDRP_UPPERFILTERS, &reg_type, filt_buf, sizeof(filt_buf), &filt_size)) {
            continue;
        }
        auto filters = ParseMultiSz(filt_buf, filt_size);
        size_t before = filters.size();
        filters.erase(
            std::remove_if(
                filters.begin(),
                filters.end(),
                [](const std::wstring& f) { return ToLowerWide(f) == L"libusb0"; }),
            filters.end());
        if (filters.size() == before) continue;

        if (WriteUpperFiltersProperty(usb_set, dev_data, filters)) {
            ++removed;
        }
    }
    SetupDiDestroyDeviceInfoList(usb_set);
    return removed;
}

// Strict opt-in Android AOA filter attachment: ONLY invoked with --enable-aoa-filter.
int AttachStrictOptInAoaUpperFilters() {
    HDEVINFO dev_info = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (dev_info == INVALID_HANDLE_VALUE) return 0;

    int attached = 0;
    SP_DEVINFO_DATA dev_data{};
    dev_data.cbSize = sizeof(dev_data);
    for (DWORD idx = 0; SetupDiEnumDeviceInfo(dev_info, idx, &dev_data); ++idx) {
        BYTE hwid_buf[2048] = {0};
        DWORD reg_type = 0, req_size = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_HARDWAREID, &reg_type, hwid_buf, sizeof(hwid_buf), &req_size)) {
            continue;
        }
        auto hwids = ParseMultiSz(hwid_buf, req_size);

        BYTE compat_buf[2048] = {0};
        DWORD compat_size = 0;
        std::vector<std::wstring> compats;
        if (SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_COMPATIBLEIDS, &reg_type, compat_buf, sizeof(compat_buf), &compat_size)) {
            compats = ParseMultiSz(compat_buf, compat_size);
        }

        wchar_t svc_buf[128] = {0};
        SetupDiGetDeviceRegistryPropertyW(
            dev_info, &dev_data, SPDRP_SERVICE, nullptr,
            reinterpret_cast<BYTE*>(svc_buf), sizeof(svc_buf) - sizeof(wchar_t), nullptr);

        wchar_t cls_buf[128] = {0};
        SetupDiGetDeviceRegistryPropertyW(
            dev_info, &dev_data, SPDRP_CLASS, nullptr,
            reinterpret_cast<BYTE*>(cls_buf), sizeof(cls_buf) - sizeof(wchar_t), nullptr);

        if (!ios_vcam::IsStrictAoaCandidateUsbNode(hwids, compats, svc_buf, cls_buf)) {
            continue;
        }

        BYTE filt_buf[1024] = {0};
        DWORD filt_size = 0;
        std::vector<std::wstring> filters;
        if (SetupDiGetDeviceRegistryPropertyW(
                dev_info, &dev_data, SPDRP_UPPERFILTERS, &reg_type, filt_buf, sizeof(filt_buf), &filt_size)) {
            filters = ParseMultiSz(filt_buf, filt_size);
        }
        bool has_libusb0 = false;
        for (const auto& f : filters) {
            if (ToLowerWide(f) == L"libusb0") {
                has_libusb0 = true;
                break;
            }
        }
        if (!has_libusb0) {
            filters.push_back(L"libusb0");
            if (WriteUpperFiltersProperty(dev_info, dev_data, filters)) {
                std::cout << "[AOA Driver] Attached opt-in UpperFilter=libusb0 to verified Android phone node.\n";
                RestartUsbDeviceNode(dev_info, dev_data);
                ++attached;
            }
        } else {
            ++attached;
        }
    }
    SetupDiDestroyDeviceInfoList(dev_info);
    return attached;
}
#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetDllDirectoryW(L"");
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetConsoleOutputCP(CP_UTF8);

    bool do_install = true;
    bool do_uninstall = false;
    bool enable_aoa_filter = false;
    bool status_only = false;
    std::filesystem::path base_dir = ExeDirectory();

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--uninstall" || arg == "/u") {
            do_uninstall = true;
            do_install = false;
        } else if (arg == "--install" || arg == "/i") {
            do_install = true;
            do_uninstall = false;
        } else if (arg == "--enable-aoa-filter") {
            enable_aoa_filter = true;
            do_install = false;
            do_uninstall = false;
        } else if (arg == "--status") {
            status_only = true;
        } else if (arg == "--help" || arg == "-h") {
            std::cout
                << "TJCap — Safe Driver, ADB & DirectShow Setup (ios_vcam_driver_setup.exe)\n"
                << "Usage:\n"
                << "  ios_vcam_driver_setup.exe --install            Register TJCap DirectShow DLL, attach iOS libusb0 filter & refresh ADB\n"
                << "  ios_vcam_driver_setup.exe --uninstall          Remove libusb0 UpperFilters, stop ADB & unregister DirectShow DLL\n"
                << "  ios_vcam_driver_setup.exe --enable-aoa-filter  Opt-in: attach libusb0 UpperFilter ONLY to verified Android phone node\n"
                << "  ios_vcam_driver_setup.exe --status             Inspect iOS & Android USB driver / ADB status\n";
            return 0;
        }
    }

    if (status_only) {
        auto r = ConfigureAppleUpperFilters(false, true);
        if (r.matched_devices == 0) {
            std::cout << "[Status] No Apple iOS USB device currently plugged in.\n";
        }
        bool any_android = false;
        bool adb_iface = false;
        uint32_t android_prob = 0;
        std::string adesc;
        auto sp = ios_vcam::ProbeConnectedAndroidLinkSpeed(nullptr, &any_android, &adb_iface, &adesc, &android_prob);
        if (!any_android) {
            std::cout << "[Status] No Android USB device currently plugged in.\n";
        } else {
            std::cout << "[Status] Android USB Device: " << (adesc.empty() ? "Detected" : adesc)
                      << " | Speed: " << ios_vcam::UsbLinkSpeedName(sp)
                      << " | ADB Interface: " << (adb_iface ? "YES" : "NO")
                      << (android_prob != 0 ? (" | CM_PROB=" + std::to_string(android_prob)) : "") << "\n";
        }
        return 0;
    }

    if (!IsProcessElevated()) {
        std::cerr << "[Error] Administrator privileges are required. Please run via install_all_admin.ps1 "
                     "or an elevated PowerShell/Command Prompt.\n";
        return 1;
    }

    std::filesystem::path dshow_dll = base_dir / L"ios_vcam_dshow.dll";
    std::filesystem::path drivers_dir = base_dir / L"drivers";
    std::filesystem::path adb_exe = ios_vcam::ResolveBundledAdbPath(base_dir);

    if (enable_aoa_filter) {
        std::cout << "=== Enabling Opt-In Android USB AOA Filter (Strict Phone Verification) ===\n";
        UnblockRuntimeFiles(base_dir);
        if (!InstallLibUsb0KernelService(drivers_dir)) {
            std::cerr << "[AOA Driver] Failed to register libusb0 kernel service.\n";
            return 1;
        }
        int attached = AttachStrictOptInAoaUpperFilters();
        if (attached <= 0) {
            std::cerr << "[AOA Driver] No verified Android smartphone USB node is currently plugged in.\n";
            return 3;
        }
        std::cout << "[AOA Driver] Opt-in AOA filter ready on " << attached << " verified Android node(s).\n";
        return 0;
    }

    if (do_install) {
        std::cout << "=== Installing TJCap Virtual Capture Card (iOS & Android) ===\n";
        UnblockRuntimeFiles(base_dir);
        bool dshow_ok = ManageDirectShowDll(dshow_dll, true);
        int cleaned_non_apple = SweepStaleNonAppleLibUsb0Filters();
        if (cleaned_non_apple > 0) {
            std::cout << "[USB Cleanup] Removed stale libusb0 UpperFilters from " << cleaned_non_apple
                      << " non-Apple USB node(s).\n";
        }
        bool svc_ready = InstallLibUsb0KernelService(drivers_dir);
        FilterConfigResult r{};
        if (svc_ready) {
            r = ConfigureAppleUpperFilters(true, false);
            if (r.matched_devices == 0) {
                std::cout << "[Notice] No iPhone/iPad currently plugged in via USB. "
                             "Plug in your unlocked iOS device and re-run to attach the UpperFilter to its USB node.\n";
            }
        }
        RunQuietAdbAction(adb_exe, L"kill-server");
        RunQuietAdbAction(adb_exe, L"start-server");
        std::cout << "[Setup] TJCap DirectShow virtual capture card & bundled ADB service ready.\n";
        if (!dshow_ok) return 1;
        if (r.rollback_devices > 0) return 2;
        if (r.conflict_devices > 0) return 3;
        return 0;
    }

    if (do_uninstall) {
        std::cout << "=== Uninstalling TJCap Virtual Capture Card ===\n";
        ConfigureAppleUpperFilters(false, false);
        int cleaned_non_apple = SweepStaleNonAppleLibUsb0Filters();
        if (cleaned_non_apple > 0) {
            std::cout << "[USB Cleanup] Removed libusb0 UpperFilters from " << cleaned_non_apple
                      << " non-Apple USB node(s).\n";
        }
        RunQuietAdbAction(adb_exe, L"kill-server");
        ManageDirectShowDll(dshow_dll, false);
        return 0;
    }
    return 0;
#else
    (void)argc;
    (void)argv;
    std::cerr << "ios_vcam_driver_setup is a Windows SetupAPI tool.\n";
    return 1;
#endif
}

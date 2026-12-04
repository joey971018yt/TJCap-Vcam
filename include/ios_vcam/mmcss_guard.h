#pragma once

#ifdef _WIN32
#include <windows.h>
#endif

namespace ios_vcam {

// RAII helper that registers the current worker thread with Windows MMCSS (avrt.dll)
// so USB I/O, H.264 decoding, and DirectShow 60fps/48kHz push loops stay smooth under
// heavy gaming or OBS encoding CPU load. Falls back cleanly to THREAD_PRIORITY_ABOVE_NORMAL.
class ScopedMmcssPriority {
public:
    explicit ScopedMmcssPriority(const wchar_t* task_name = L"Pro Audio", int fallback_priority = 1) {
#ifdef _WIN32
        prev_priority_ = GetThreadPriority(GetCurrentThread());
        avrt_mod_ = LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (avrt_mod_) {
            using SetCharsFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
            auto set_fn = reinterpret_cast<SetCharsFn>(
                reinterpret_cast<void*>(GetProcAddress(avrt_mod_, "AvSetMmThreadCharacteristicsW")));
            revert_fn_ = reinterpret_cast<void*>(
                GetProcAddress(avrt_mod_, "AvRevertMmThreadCharacteristics"));
            if (set_fn && revert_fn_) {
                DWORD task_idx = 0;
                mmcss_handle_ = set_fn(task_name ? task_name : L"Pro Audio", &task_idx);
            }
        }
        if (!mmcss_handle_ && fallback_priority != 0) {
            if (SetThreadPriority(GetCurrentThread(), fallback_priority)) {
                used_fallback_priority_ = true;
            }
        }
#else
        (void)task_name;
        (void)fallback_priority;
#endif
    }

    ~ScopedMmcssPriority() {
#ifdef _WIN32
        if (mmcss_handle_ && revert_fn_) {
            using RevertFn = BOOL(WINAPI*)(HANDLE);
            auto revert = reinterpret_cast<RevertFn>(revert_fn_);
            revert(mmcss_handle_);
            mmcss_handle_ = nullptr;
        }
        if (used_fallback_priority_ && prev_priority_ != THREAD_PRIORITY_ERROR_RETURN) {
            SetThreadPriority(GetCurrentThread(), prev_priority_);
        }
        if (avrt_mod_) {
            FreeLibrary(avrt_mod_);
            avrt_mod_ = nullptr;
        }
#endif
    }

    ScopedMmcssPriority(const ScopedMmcssPriority&) = delete;
    ScopedMmcssPriority& operator=(const ScopedMmcssPriority&) = delete;

private:
#ifdef _WIN32
    HMODULE avrt_mod_ = nullptr;
    HANDLE mmcss_handle_ = nullptr;
    void* revert_fn_ = nullptr;
    int prev_priority_ = THREAD_PRIORITY_ERROR_RETURN;
    bool used_fallback_priority_ = false;
#endif
};

}  // namespace ios_vcam

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <span>
#include <string>

namespace ios_vcam {

struct DecodedNV12View {
    const uint8_t* y_plane = nullptr;
    uint32_t y_stride = 0;
    const uint8_t* uv_plane = nullptr;
    uint32_t uv_stride = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint64_t pts_ns = 0;
};

class MfH264Decoder {
public:
    using OnDecodedFrameFn = std::function<void(const DecodedNV12View&)>;

    MfH264Decoder();
    ~MfH264Decoder();

    MfH264Decoder(const MfH264Decoder&) = delete;
    MfH264Decoder& operator=(const MfH264Decoder&) = delete;

    bool Initialize(bool prefer_d3d11_hw = true, std::string* out_error = nullptr);
    void Shutdown();

    bool DecodeAnnexB(
        std::span<const uint8_t> annexb_nalus,
        uint64_t pts_ns,
        uint32_t hint_width,
        uint32_t hint_height,
        const OnDecodedFrameFn& on_frame);

    bool IsHardwareAccelerated() const { return hw_accelerated_.load(std::memory_order_acquire); }
    uint64_t DecodedFrameCount() const { return decoded_frames_.load(std::memory_order_relaxed); }

    // One-line snapshot of decoder state (HW/SW, GPU adapter, dims, last HRESULTs, counters)
    std::string GetDecoderDiagSummary() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
    std::atomic<bool> hw_accelerated_{false};
    mutable std::mutex diag_mtx_;
    std::string gpu_adapter_name_;
    std::string init_stage_note_;
    std::atomic<uint64_t> input_samples_{0};
    std::atomic<uint64_t> input_fail_count_{0};
    std::atomic<uint64_t> decoded_frames_{0};
    std::atomic<uint64_t> stream_change_count_{0};
    std::atomic<int32_t> last_input_hr_{0};
    std::atomic<int32_t> last_output_hr_{0};
    std::atomic<uint32_t> diag_coded_w_{0};
    std::atomic<uint32_t> diag_coded_h_{0};
    std::atomic<uint32_t> diag_crop_w_{0};
    std::atomic<uint32_t> diag_crop_h_{0};
};

}  // namespace ios_vcam

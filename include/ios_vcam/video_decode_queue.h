#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <utility>

namespace ios_vcam {

template <typename PacketT>
struct QueuedVideoFrame {
    PacketT packet;
    std::chrono::steady_clock::time_point enqueue_tp{};
};

// Bounded single-producer / single-consumer async video decode queue that decouples
// the USB/ADB transport RX thread from H.264 decoding, GPU->CPU readback, and NV12 scaling.
// Works identically for both iOS (EncodedVideoPacket) and Android (AndroidEncodedVideoPacket).
// Under temporary decode spikes, evicts the oldest non-IDR delta frame first so
// end-to-end latency stays bounded without corrupting keyframe recovery.
template <typename PacketT>
class BoundedVideoDecodeQueue {
public:
    explicit BoundedVideoDecodeQueue(size_t max_depth = 2U)
        : max_depth_(max_depth > 0 ? max_depth : 1U) {}

    // Returns true if an older queued frame had to be evicted to keep latency bounded.
    bool Push(
        PacketT&& pkt,
        std::chrono::steady_clock::time_point enqueue_tp = std::chrono::steady_clock::now()) {
        bool evicted = false;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            if (stopped_) {
                return false;
            }
            if (queue_.size() >= max_depth_) {
                auto victim = queue_.end();
                for (auto it = queue_.begin(); it != queue_.end(); ++it) {
                    if (!it->packet.is_keyframe) {
                        victim = it;
                        break;
                    }
                }
                if (victim == queue_.end()) {
                    victim = queue_.begin();
                }
                queue_.erase(victim);
                ++dropped_count_;
                evicted = true;
            }
            queue_.push_back(QueuedVideoFrame<PacketT>{std::move(pkt), enqueue_tp});
        }
        cv_.notify_one();
        return evicted;
    }

    bool Pop(QueuedVideoFrame<PacketT>& out) {
        std::unique_lock<std::mutex> lk(mtx_);
        cv_.wait(lk, [this]() { return stopped_ || !queue_.empty(); });
        if (queue_.empty()) {
            return false;
        }
        if (stopped_ && discard_on_stop_) {
            queue_.clear();
            return false;
        }
        out = std::move(queue_.front());
        queue_.pop_front();
        return true;
    }

    void Stop(bool discard_pending = true) {
        {
            std::lock_guard<std::mutex> lk(mtx_);
            stopped_ = true;
            discard_on_stop_ = discard_pending;
            if (discard_pending) {
                queue_.clear();
            }
        }
        cv_.notify_all();
    }

    uint64_t DroppedCount() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return dropped_count_;
    }

    size_t PendingCount() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return queue_.size();
    }

private:
    const size_t max_depth_;
    mutable std::mutex mtx_;
    std::condition_variable cv_;
    std::deque<QueuedVideoFrame<PacketT>> queue_;
    bool stopped_ = false;
    bool discard_on_stop_ = true;
    uint64_t dropped_count_ = 0;
};

}  // namespace ios_vcam

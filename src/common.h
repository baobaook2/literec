#pragma once

#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace lr {

struct MonitorInfo {
    int adapterIndex = 0;
    int outputIndex = 0;
    std::wstring name;
    RECT rect{};
    int width = 0;
    int height = 0;
};

struct FramePacket {
    std::vector<uint8_t> data; // Pre-allocated tightly-packed BGRA (width * height * 4)
    int width = 0;
    int height = 0;
    int64_t timestampHns = 0; // 100-nanosecond units
};

// Fixed-size bounded ring buffer to strictly cap RAM usage during capture/encode.
class FrameRingBuffer {
public:
    void Configure(size_t slotCount, size_t maxBytesPerFrame) {
        std::lock_guard<std::mutex> lock(mutex_);
        slots_.clear();
        slots_.resize(slotCount);
        for (auto& s : slots_) {
            s.data.assign(maxBytesPerFrame, 0);
            s.width = 0;
            s.height = 0;
            s.timestampHns = 0;
        }
        head_ = 0;
        tail_ = 0;
        count_ = 0;
        maxBytesPerFrame_ = maxBytesPerFrame;
        closed_ = false;
    }

    void ReleaseMemory() {
        std::lock_guard<std::mutex> lock(mutex_);
        slots_.clear();
        slots_.shrink_to_fit();
        head_ = 0;
        tail_ = 0;
        count_ = 0;
        closed_ = true;
    }

    void Close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        cvNotEmpty_.notify_all();
        cvNotFull_.notify_all();
    }

    // Acquire a writable slot (drops oldest frame if full to keep latency low and avoid blocking capture).
    FramePacket* BeginWrite(int width, int height, int64_t tsHns, bool dropOldestIfFull = true) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (closed_ || slots_.empty()) {
            return nullptr;
        }
        if (count_ == slots_.size()) {
            if (dropOldestIfFull) {
                head_ = (head_ + 1) % slots_.size();
                --count_;
            } else {
                cvNotFull_.wait(lock, [&]() { return closed_ || count_ < slots_.size(); });
                if (closed_) return nullptr;
            }
        }
        FramePacket* slot = &slots_[tail_];
        if (slot->data.size() < maxBytesPerFrame_) {
            slot->data.resize(maxBytesPerFrame_);
        }
        slot->width = width;
        slot->height = height;
        slot->timestampHns = tsHns;
        return slot;
    }

    void CommitWrite() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_ || slots_.empty()) return;
            tail_ = (tail_ + 1) % slots_.size();
            ++count_;
        }
        cvNotEmpty_.notify_one();
    }

    bool Pop(FramePacket& out) {
        std::unique_lock<std::mutex> lock(mutex_);
        cvNotEmpty_.wait(lock, [&]() { return closed_ || count_ > 0; });
        if (count_ == 0) return false;
        FramePacket& slot = slots_[head_];
        out.width = slot.width;
        out.height = slot.height;
        out.timestampHns = slot.timestampHns;
        out.data.swap(slot.data); // Zero-copy buffer swap
        head_ = (head_ + 1) % slots_.size();
        --count_;
        cvNotFull_.notify_one();
        return true;
    }

    void ReturnBuffer(FramePacket& used) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (slots_.empty()) return;
        size_t idx = (head_ + slots_.size() - 1) % slots_.size();
        if (slots_[idx].data.capacity() < used.data.capacity()) {
            slots_[idx].data.swap(used.data);
        }
    }

private:
    std::vector<FramePacket> slots_;
    size_t head_ = 0;
    size_t tail_ = 0;
    size_t count_ = 0;
    size_t maxBytesPerFrame_ = 0;
    bool closed_ = false;
    std::mutex mutex_;
    std::condition_variable cvNotEmpty_;
    std::condition_variable cvNotFull_;
};

inline std::wstring GetExeDirectory() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    size_t pos = s.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : s.substr(0, pos);
}

inline std::wstring FormatBytes(uint64_t bytes) {
    wchar_t buf[64]{};
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    if (mb >= 1024.0) {
        swprintf_s(buf, L"%.2f GB", mb / 1024.0);
    } else if (mb >= 1.0) {
        swprintf_s(buf, L"%.1f MB", mb);
    } else {
        swprintf_s(buf, L"%.0f KB", static_cast<double>(bytes) / 1024.0);
    }
    return buf;
}

inline std::wstring FormatDuration(int64_t seconds) {
    if (seconds < 0) seconds = 0;
    int64_t h = seconds / 3600;
    int64_t m = (seconds % 3600) / 60;
    int64_t s = seconds % 60;
    wchar_t buf[32]{};
    swprintf_s(buf, L"%02lld:%02lld:%02lld", h, m, s);
    return buf;
}

inline int MakeEven(int v) {
    if (v < 2) return 2;
    return v & ~1;
}

} // namespace lr

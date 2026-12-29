#pragma once

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <vector>

#include "frame.hpp"

// Fixed-capacity ring of frames addressed by absolute sequence numbers.
// The reader thread pushes; the TemporalPlayer reads (by copy) frames that
// are `latency` behind the writer, which is what makes jumps back / repeats
// / slow motion possible. When full, the oldest frames are overwritten.
class RingBuffer {
public:
    explicit RingBuffer(size_t capacity) : capacity_(std::max<size_t>(capacity, 1)), slots_(capacity_) {}

    void push(Frame&& frame) {
        std::lock_guard<std::mutex> lk(mutex_);
        slots_[size_t(nextSeq_ % int64_t(capacity_))] = std::move(frame);
        ++nextSeq_;
        if (count_ < int64_t(capacity_)) ++count_;
    }

    // Copies the frame with the given absolute sequence number.
    bool getCopy(int64_t seq, Frame& out) const {
        std::lock_guard<std::mutex> lk(mutex_);
        if (seq < oldestSeqLocked() || seq >= nextSeq_) return false;
        out = slots_[size_t(seq % int64_t(capacity_))];
        return true;
    }

    int64_t nextSeq() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return nextSeq_;
    }
    int64_t oldestSeq() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return oldestSeqLocked();
    }
    size_t capacity() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return capacity_;
    }
    size_t size() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return size_t(count_);
    }

    // Resizes while preserving the newest frames (sequence numbers kept).
    void resize(size_t newCapacity) {
        newCapacity = std::max<size_t>(newCapacity, 1);
        std::lock_guard<std::mutex> lk(mutex_);
        if (newCapacity == capacity_) return;
        std::vector<Frame> fresh(newCapacity);
        int64_t keep = std::min<int64_t>(count_, int64_t(newCapacity));
        int64_t first = nextSeq_ - keep;
        for (int64_t s = first; s < nextSeq_; ++s) {
            fresh[size_t(s % int64_t(newCapacity))] =
                slots_[size_t(s % int64_t(capacity_))];
        }
        slots_ = std::move(fresh);
        capacity_ = newCapacity;
        count_ = keep;
    }

private:
    int64_t oldestSeqLocked() const { return nextSeq_ - count_; }

    mutable std::mutex mutex_;
    size_t capacity_;
    std::vector<Frame> slots_;
    int64_t nextSeq_ = 0;
    int64_t count_ = 0;
};

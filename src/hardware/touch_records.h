#pragma once
#include <array>
#include <cstdint>
#include <span>
namespace flint::hardware {
struct RawTouch {
    uint64_t at{}, generation{};
    int x{}, y{};
    bool valid{}, down{}, releasePoint{};
};
// Caller supplies synchronization. Overflow invalidates the entire old gesture;
// the Core adapter must cancel before it interprets the retained records.
class TouchRecords {
public:
    bool empty() const {
        return count_ == 0;
    }
    void discard() {
        head_ = count_ = 0;
        overflow_ = false;
    }
    void push(RawTouch sample) {
        if (count_ && sample.valid) {
            const auto &last = records_[(head_ + count_ - 1) % records_.size()];
            if (last.valid && last.generation == sample.generation && last.down == sample.down &&
                (!sample.down || (last.x == sample.x && last.y == sample.y))) {
                // Repeated idle reports and stationary contacts carry no new input.
                // Keep the original timestamp for gesture velocity and release.
                ++coalesced_;
                return;
            }
        }
        // Painting may span many reports. Keep the initial contact, the latest two
        // positions for velocity and one free slot for release. Never merge across
        // an error, release or runtime boundary.
        if (count_ >= records_.size() - 1 && sample.valid && sample.down) {
            const auto tail = (head_ + count_ - 1) % records_.size();
            auto &last = records_[tail];
            auto &previous = records_[(tail + records_.size() - 1) % records_.size()];
            const auto &before = records_[(tail + records_.size() - 2) % records_.size()];
            const auto sameContact = [&sample](const RawTouch &r) {
                return r.valid && r.down && r.generation == sample.generation;
            };
            if (sameContact(before) && sameContact(previous) && sameContact(last)) {
                previous = last;
                last = sample;
                ++coalesced_;
                return;
            }
        }
        if (count_ == records_.size()) {
            head_ = count_ = 0;
            overflow_ = true;
            ++overflows_;
        }
        records_[(head_ + count_) % records_.size()] = sample;
        ++count_;
    }
    size_t drain(std::span<RawTouch> output, bool &lost) {
        lost = overflow_;
        overflow_ = false;
        size_t size{};
        while (count_ && size < output.size()) {
            output[size++] = records_[head_];
            head_ = (head_ + 1) % records_.size();
            --count_;
        }
        return size;
    }
    uint32_t coalesced() const {
        return coalesced_;
    }
    uint32_t overflows() const {
        return overflows_;
    }

private:
    std::array<RawTouch, 16> records_{};
    size_t head_{}, count_{};
    uint32_t coalesced_{}, overflows_{};
    bool overflow_{};
};
} // namespace flint::hardware

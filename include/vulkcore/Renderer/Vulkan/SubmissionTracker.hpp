#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include "vulkcore/Core/Config.hpp"

namespace VulkCore {

// Graphics submissions use a single ordered queue. Presentation semaphores
// are deliberately excluded from fence-based retirement.
class SubmissionTracker {
public:
    void acquired(std::uint32_t image, std::size_t imageCount) {
        if (pending_ || image >= imageCount) throw std::logic_error("Invalid swapchain acquisition");
        pending_ = image;
    }
    void requireImage(std::uint32_t image) const {
        if (!pending_ || image != *pending_) throw std::logic_error("Frame is not acquired");
    }
    void submitted(std::size_t slot, std::uint32_t image) {
        requireImage(image);
        slots_.at(slot) = ++last_;
        pending_.reset();
    }
    void signaled(std::size_t slot) { completed_ = std::max(completed_, slots_.at(slot)); }
    void idle() { completed_ = last_; }
    std::uint64_t last() const { return last_; }
    std::uint64_t completed() const { return completed_; }

private:
    std::optional<std::uint32_t> pending_;
    std::array<std::uint64_t, kMaxFramesInFlight> slots_{};
    std::uint64_t last_ = 0, completed_ = 0;
};

} // namespace VulkCore

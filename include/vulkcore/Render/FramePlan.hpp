#pragma once

#include <cstdint>

namespace VulkCore {

enum class FramePath { Loading, DirectSdr, OffscreenSdr, Hdr };

struct FramePlan {
    FramePath path;
    bool snapshot;
    bool offscreenOpaque;
    bool preview;
    bool readback;
    std::uint32_t postEffect;
};

constexpr FramePlan chooseFramePlan(bool loading, bool hdr, bool directSupported, bool snapshot,
                                    std::uint32_t post, bool preview, bool capture) {
    if (loading) return {FramePath::Loading, false, false, false, capture, 0};
    const bool direct = !hdr && directSupported && !snapshot && post == 0;
    const auto path = hdr ? FramePath::Hdr : direct ? FramePath::DirectSdr : FramePath::OffscreenSdr;
    return {path, snapshot, snapshot || path == FramePath::OffscreenSdr, preview, capture, post};
}

} // namespace VulkCore

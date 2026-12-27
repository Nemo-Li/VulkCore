#pragma once

#include <cmath>
#include <chrono>
#include <utility>
#include "vulkcore/Render/RenderPacket.hpp"

namespace VulkCore {

enum class PresentStatus { Presented, Suboptimal, OutOfDate, Suspended };
constexpr bool wasPresented(PresentStatus status) {
    return status == PresentStatus::Presented || status == PresentStatus::Suboptimal;
}

struct FrameTicket {
    FrameTicket() = default;
    FrameTicket(const FrameTicket&) = delete;
    FrameTicket& operator=(const FrameTicket&) = delete;
    std::uint32_t imageIndex = 0;
    bool capture = false;
};

struct FrameTiming {
    float elapsed, delta, transitionDelta;
    std::optional<float> captureTime;

    static FrameTiming sample(float elapsed, float previous, std::optional<float> capture) {
        const float raw = std::max(0.0f, elapsed - previous);
        return {elapsed, capture ? std::min(*capture, 1.0f / 60.0f) : std::min(raw, 0.1f), raw, capture};
    }

    template<class Step, class Skin>
    void advance(Step step, Skin skin) const {
        if (!captureTime) {
            step(elapsed, delta);
            skin(delta);
            return;
        }
        const float target = std::clamp(*captureTime, 0.0f, 3600.0f);
        const int count = std::max(1, static_cast<int>(std::ceil(target / (1.0f / 30.0f))));
        const float dt = target / static_cast<float>(count);
        for (int i = 1; i <= count; ++i) step(dt * static_cast<float>(i), dt);
        skin(target);
    }
};

struct FrameMetrics {
    using Clock = std::chrono::steady_clock;
    static double elapsedMs(Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    }
    double simulationMs{}, extractMs{}, recordMs{};
    std::uint64_t uploadBytes{};
    std::optional<double> gpuMs;
};

class FrameCoordinator {
public:
    template<class Backend, class Source>
    PresentStatus run(Backend& backend, Source& source, FrameMetrics* metrics = nullptr) {
        backend.beforeFrame();
        FrameTicket ticket;
        if (auto skip = backend.acquireFrame(ticket)) return *skip;
        try {
            ticket.capture = backend.prepareCapture();
            RenderPacket packet;
            if (backend.loadingFrame()) {
                backend.buildSceneLoadingFrame();
                packet.loading = true;
            } else {
                const bool hovered = backend.buildImGuiFrame();
                const auto timing = source.frameTiming();
                FrameMetrics::Clock::time_point start;
                if (metrics) start = FrameMetrics::Clock::now();
                source.simulateFrame(timing, hovered, storage_);
                if (metrics) {
                    metrics->simulationMs = FrameMetrics::elapsedMs(start);
                    start = FrameMetrics::Clock::now();
                }
                packet = source.extractFrame(timing, hovered, storage_);
                if (metrics) metrics->extractMs = FrameMetrics::elapsedMs(start);
            }
            const auto status = backend.submitFrame(std::move(ticket), packet);
            storage_.clear();
            return status;
        } catch (...) {
            storage_.clear();
            backend.abandonFrame();
            throw;
        }
    }

private:
    FrameStorage storage_;
};

} // namespace VulkCore

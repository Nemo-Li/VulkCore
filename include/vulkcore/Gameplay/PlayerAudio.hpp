#pragma once

#include "vulkcore/Gameplay/PlayerSettings.hpp"
#include <filesystem>
#include <memory>
#include <span>

namespace VulkCore {

// The simulation owns action timing. Audio consumes one snapshot per rendered frame.
class PlayerAudio {
public:
    struct Frame {
        bool basicStarted = false;
        PlayerSkill cast = PlayerSkill::None;
        float dashTime = 0;
        float strikePhase = 0;
        bool resting = false;
        float restTime = 0;
        PlayerGesture gesture = PlayerGesture::None;
    };

    enum class Output { Device, Offline };
    // A scene without a voiced character can use just the music channel.
    explicit PlayerAudio(const std::filesystem::path& directory = {}, Output output = Output::Device);
    ~PlayerAudio();
    bool playMusic(const std::filesystem::path& path);
    void update(const Frame& frame);
    void hitQ();
    bool renderStereo(std::span<float> samples);

private:
    struct Mixer;
    std::unique_ptr<Mixer> mixer_;
};

} // namespace VulkCore

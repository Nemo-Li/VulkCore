#include "vulkcore/Gameplay/PlayerAudio.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

using namespace VulkCore;

int main() {
    const auto assets = std::filesystem::path(VULKCORE_ASSET_DIR);
    const auto clips = assets / "audio/yasuo/high_noon";
    PlayerAudio audio(clips, PlayerAudio::Output::Offline);
    const auto hasSignal = [](PlayerAudio& mixer, int blocks) {
        float peak = 0;
        std::array<float, 960> samples{};
        for (int i = 0; i < blocks; ++i) {
            if (!mixer.renderStereo(samples)) throw std::runtime_error("offline mixer unavailable");
            for (float sample : samples) {
                if (!std::isfinite(sample)) throw std::runtime_error("invalid audio sample");
                peak = std::max(peak, std::abs(sample));
            }
        }
        return peak > 0.0001f;
    };
    const auto audible = [&](int blocks) { return hasSignal(audio, blocks); };
    const auto once = [&](const char* name) {
        if (!audible(500) || audible(10)) throw std::runtime_error(name);
    };
    audio.update({});
    if (audible(10)) throw std::runtime_error("phantom action");
    audio.update({.basicStarted = true});
    once("basic");
    for (auto skill : {PlayerSkill::Q, PlayerSkill::W, PlayerSkill::E, PlayerSkill::R}) {
        audio.update({.cast = skill});
        once("skill cast");
        if (skill == PlayerSkill::Q) {
            audio.hitQ();
            once("Q hit");
        }
        if (skill == PlayerSkill::E || skill == PlayerSkill::R) {
            const PlayerAudio::Frame impact{.dashTime = 0.15f, .strikePhase = 0.75f};
            audio.update(impact);
            once("finishing hit");
            audio.update(impact);
            if (audible(20)) throw std::runtime_error("repeated impact");
        }
    }
    audio.update({.resting = true, .restTime = 0.5f});
    if (audible(10)) throw std::runtime_error("short pause");
    audio.update({.resting = true, .restTime = 1.2f});
    once("sheath");
    for (auto gesture : {PlayerGesture::Joke, PlayerGesture::Taunt, PlayerGesture::Laugh}) {
        const PlayerAudio::Frame idle{.resting = true, .restTime = 30, .gesture = gesture};
        audio.update(idle);
        if (!audible(50)) throw std::runtime_error("idle gesture");
        audio.update({});
        audible(5);
        if (audible(50)) throw std::runtime_error("interrupted gesture");
    }

    PlayerAudio music({}, PlayerAudio::Output::Offline);
    if (music.playMusic(assets / "missing.mp3") || hasSignal(music, 10))
        throw std::runtime_error("missing music should be silent");
    // Use a short clip to exercise the loop boundary without depending on the score's length.
    if (!music.playMusic(clips / "idle/SFX_Joke.ogg") || !hasSignal(music, 500) || !hasSignal(music, 500))
        throw std::runtime_error("music did not loop");
    if (!music.playMusic(assets / "anime_meadow/meadow.mp3") || !hasSignal(music, 300))
        throw std::runtime_error("meadow music did not play");
}

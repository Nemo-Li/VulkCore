#include "vulkcore/Gameplay/PlayerAudio.hpp"
#include "miniaudio.h"

#include <algorithm>
#include <iostream>
#include <random>
#include <vector>

namespace VulkCore {

struct PlayerAudio::Mixer {
    struct Clip {
        ma_sound sound{};
        bool loaded = false;
        bool load(ma_engine& engine, const std::filesystem::path& path, ma_uint32 flags) {
            flags |= MA_SOUND_FLAG_NO_SPATIALIZATION;
#ifdef _WIN32
            loaded = ma_sound_init_from_file_w(&engine, path.c_str(), flags, nullptr, nullptr, &sound) == MA_SUCCESS;
#else
            loaded = ma_sound_init_from_file(&engine, path.c_str(), flags, nullptr, nullptr, &sound) == MA_SUCCESS;
#endif
            return loaded;
        }
        ~Clip() { if (loaded) ma_sound_uninit(&sound); }
    };
    using Bank = std::vector<std::unique_ptr<Clip>>;
    // Declared before the banks so that all sounds detach before their engine is released.
    struct Engine {
        ma_engine handle{};
        bool ready = false;
        ~Engine() { if (ready) ma_engine_uninit(&handle); }
    } engine;
    bool offline = false;
    std::unique_ptr<Clip> music;
    std::minstd_rand random{197};
    Bank basic, q, w, e, r, qHit, eHit, rHit, sheath, joke, taunt, laugh;
    Bank basicVoice, qVoice, wVoice, eVoice, rVoice, jokeVoice, tauntVoice, laughVoice;
    ma_sound* voice = nullptr;
    ma_sound* idleSound = nullptr;
    PlayerGesture gesture = PlayerGesture::None;
    bool sheathed = false;
    bool ePending = false;
    bool rPending = false;

    void load(const std::filesystem::path& root) {
        const auto add = [&](Bank& bank, const char* stem, int count = 0) {
            for (int i = 0; i < std::max(1, count); ++i) {
                const auto path = root / (std::string(stem) + (count ? "_" + std::to_string(i) : "") + ".ogg");
                auto clip = std::make_unique<Clip>();
                if (clip->load(engine.handle, path, MA_SOUND_FLAG_DECODE)) {
                    bank.push_back(std::move(clip));
                } else {
                    std::cerr << "Cannot load player audio " << path << '\n';
                }
            }
        };
        add(basic, "base_alternatives/attack/SFX_BasicAttack_OnCast", 6);
        add(q, "base_alternatives/Q/SFX_Q3_W_OnCast", 5);
        add(qHit, "base_alternatives/Q/SFX_Q_hit", 4);
        add(w, "skills/W/SFX_W_MovingWall_OnCast", 4);
        add(e, "skills/E/SFX_E_cast", 4);
        add(eHit, "skills/E/SFX_E_hit", 4);
        add(r, "skills/R/SFX_R_DummySpell_OnCast", 3);
        add(rHit, "skills/R/SFX_R_KnockUpCombo_hit_land", 4);
        add(sheath, "base_alternatives/idle/SFX_Idle_SheathSpark_buffactivate", 2);
        add(joke, "idle/SFX_Joke");
        add(taunt, "idle/SFX_Taunt_buffactivate");
        add(taunt, "idle/SFX_Taunt2_buffactivate");
        add(laugh, "idle/SFX_Laugh");
        add(basicVoice, "voice_en/attack/BasicAttack", 4);
        add(qVoice, "voice_en/attack/Q3", 2);
        add(wVoice, "voice_en/attack/W", 3);
        add(eVoice, "voice_en/attack/EDash", 4);
        add(rVoice, "voice_en/attack/R", 3);
        add(jokeVoice, "voice_en/idle/Joke", 3);
        add(tauntVoice, "voice_en/idle/Taunt", 3);
        add(laughVoice, "voice_en/idle/Laugh", 4);
    }

    ma_sound* play(Bank& bank, float volume = 0.55f) {
        if (bank.empty()) return nullptr;
        auto* sound = &bank[std::uniform_int_distribution<std::size_t>(0, bank.size()-1)(random)]->sound;
        ma_sound_stop(sound);
        ma_sound_seek_to_pcm_frame(sound, 0);
        ma_sound_set_volume(sound, volume);
        ma_sound_start(sound);
        return sound;
    }

    ma_sound* action(Bank& effect, Bank& speech) {
        if (voice) ma_sound_stop(voice);
        auto* sound = play(effect);
        voice = play(speech, 0.42f);
        return sound;
    }

    void update(const Frame& frame) {
        const auto next = frame.resting ? frame.gesture : PlayerGesture::None;
        if (next != gesture) {
            if (idleSound) ma_sound_stop(idleSound);
            if (gesture != PlayerGesture::None && voice) ma_sound_stop(voice);
            gesture = next;
            idleSound = nullptr;
            if (next == PlayerGesture::Joke) idleSound = action(joke, jokeVoice);
            if (next == PlayerGesture::Taunt) idleSound = action(taunt, tauntVoice);
            if (next == PlayerGesture::Laugh) idleSound = action(laugh, laughVoice);
        }
        if (!frame.resting) {
            if (idleSound) ma_sound_stop(idleSound);
            idleSound = nullptr;
            sheathed = false;
        } else if (!sheathed && next == PlayerGesture::None && frame.restTime >= 1.0f) {
            idleSound = play(sheath, 0.35f);
            sheathed = true;
        }
        if (frame.basicStarted) action(basic, basicVoice);
        switch (frame.cast) {
        case PlayerSkill::Q: action(q, qVoice); break;
        case PlayerSkill::W: action(w, wVoice); break;
        case PlayerSkill::E: action(e, eVoice); ePending = true; break;
        case PlayerSkill::R: action(r, rVoice); rPending = true; break;
        case PlayerSkill::None: break;
        }
        if (ePending && frame.dashTime >= 0.125f) {
            play(eHit);
            ePending = false;
        }
        if (rPending && frame.strikePhase >= 0.72f) {
            play(rHit);
            rPending = false;
        }
    }
};

PlayerAudio::PlayerAudio(const std::filesystem::path& directory, Output output) {
    auto mixer = std::make_unique<Mixer>();
    auto config = ma_engine_config_init();
    mixer->offline = output == Output::Offline;
    config.noDevice = mixer->offline;
    config.channels = 2;
    config.sampleRate = 48000;
    if (ma_engine_init(&config, &mixer->engine.handle) != MA_SUCCESS) {
        std::cerr << "Player audio device unavailable\n";
        return;
    }
    mixer->engine.ready = true;
    if (!directory.empty()) mixer->load(directory);
    mixer_ = std::move(mixer);
}

PlayerAudio::~PlayerAudio() = default;

bool PlayerAudio::playMusic(const std::filesystem::path& path) {
    if (!mixer_) return false;
    auto clip = std::make_unique<Mixer::Clip>();
    // Offline rendering can run faster than the streaming thread can refill its buffers.
    const auto flags = MA_SOUND_FLAG_LOOPING | (mixer_->offline ? 0 : MA_SOUND_FLAG_STREAM);
    if (!clip->load(mixer_->engine.handle, path, flags)) return false;
    ma_sound_set_volume(&clip->sound, 0.35f);
    ma_sound_set_fade_in_milliseconds(&clip->sound, 0.0f, 1.0f, 700);
    if (ma_sound_start(&clip->sound) != MA_SUCCESS) return false;
    mixer_->music = std::move(clip);
    return true;
}

void PlayerAudio::update(const Frame& frame) {
    if (mixer_) mixer_->update(frame);
}

void PlayerAudio::hitQ() {
    if (mixer_) mixer_->play(mixer_->qHit);
}

bool PlayerAudio::renderStereo(std::span<float> samples) {
    return mixer_ && mixer_->offline && samples.size() % 2 == 0 &&
        ma_engine_read_pcm_frames(&mixer_->engine.handle, samples.data(), samples.size() / 2, nullptr) == MA_SUCCESS;
}

} // namespace VulkCore

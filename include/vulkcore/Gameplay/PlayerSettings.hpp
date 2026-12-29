#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace VulkCore {

enum class PlayerGesture { None, Joke, Taunt, Laugh, Dance };
enum class PlayerSkill : std::uint8_t { Q, W, E, R, None };
inline constexpr std::string_view kPlayerSkillKeys = "QWER";
inline constexpr auto kPlayerSkillCount = static_cast<std::size_t>(PlayerSkill::None);

struct PlayerSettings {
    static constexpr float kBotwLinkHeight = 1.58f;
    static constexpr float kBotwLinkRadius = 0.27f;
    static constexpr float kDefaultCameraFollowDistance = 2.0f;
    static constexpr float kMinCameraFollowDistance = 0.75f;
    static constexpr float kMaxCameraFollowDistance = 20.0f;
    static constexpr float kMinCameraHeight = 0.5f;
    static constexpr float kMaxCameraHeight = 20.0f;
    static constexpr float kDefaultMoveSpeedMultiplier = 1.0f;
    static constexpr float kMinMoveSpeedMultiplier = 0.1f;
    static constexpr float kMaxMoveSpeedMultiplier = 5.0f;
};

} // namespace VulkCore

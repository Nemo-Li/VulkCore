#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace VulkCore {

// One nibble per material in the GPU map. Keep in sync with sampleTerrainLayer.
enum class CliffMaterial : std::uint8_t { Meadow = 0, Stone = 1, Snow = 2, Volcanic = 3, RedRock = 4 };

constexpr CliffMaterial cliffMaterial(std::string_view name) {
    if (name.starts_with("Snow_")) return CliffMaterial::Snow;
    if (!name.starts_with("Rock_")) return CliffMaterial::Meadow;
    if (name.find("Snow") != name.npos) return CliffMaterial::Snow;
    if (name.starts_with("Rock_DeathMountain") || name.starts_with("Rock_Volcan")) {
        return CliffMaterial::Volcanic;
    }
    if (name.starts_with("Rock_Red") || name.starts_with("Rock_Orange") ||
        name.starts_with("Rock_HorizontallyCliff")) return CliffMaterial::RedRock;
    // Only the common rocks and vegetated ledges take the meadow moss treatment.
    if (name == "Rock_LargeCliff_A" || name.starts_with("Rock_RoughRock") ||
        name.starts_with("Rock_NoisyRock") || name.starts_with("Rock_Gravel") ||
        name.find("AndGrass") != name.npos || name.find("Moss") != name.npos) {
        return CliffMaterial::Meadow;
    }
    return CliffMaterial::Stone;
}

// The upload buffer already uses compact array indices, including the gutters.
// Reuse its unused alpha byte only after baking, leaving the source .mate intact.
inline void encodeCliffMaterials(std::span<std::uint8_t> pixels,
    const std::array<CliffMaterial, 256>& layers) {
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        const auto first = static_cast<std::uint8_t>(layers[pixels[i]]);
        const auto second = static_cast<std::uint8_t>(layers[pixels[i + 1]]);
        pixels[i + 3] = static_cast<std::uint8_t>(first | (second << 4));
    }
}

} // namespace VulkCore

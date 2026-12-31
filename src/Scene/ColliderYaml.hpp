#pragma once

#include "vulkcore/Scene/SceneTypes.hpp"
#include <yaml-cpp/yaml.h>
#include <array>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string_view>

namespace VulkCore::collider_yaml {

inline constexpr std::array names{"None", "Box", "Sphere", "Capsule", "ConvexHull", "TriangleMesh",
                                  "Compound", "Character", "GravityBox"};

inline YAML::Node load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Cannot open collision configuration: " + path.string());
    auto data = YAML::Load(file);
    if (!data.IsMap()) throw std::runtime_error("Expected a collision mapping in " + path.string());
    return data;
}

inline ColliderConfig parse(const YAML::Node& item) {
    const auto name = item["type"].as<std::string>();
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (name != names[i]) continue;
        ColliderConfig result{static_cast<ColliderType>(i)};
        if (result.type == ColliderType::Character) {
            const float h = item["height"].as<float>(), r = item["radius"].as<float>();
            if (!std::isfinite(h) || !std::isfinite(r) || r <= 0 || h < 2 * r)
                throw std::runtime_error("Invalid character capsule dimensions");
            result.capsule = {h, r};
        }
        return result;
    }
    throw std::runtime_error("Unknown collider type: " + name);
}

} // namespace VulkCore::collider_yaml

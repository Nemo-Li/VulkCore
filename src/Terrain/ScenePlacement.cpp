#include "vulkcore/Terrain/ScenePlacement.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>

namespace VulkCore {
namespace {

constexpr float tau = 2.0f * std::numbers::pi_v<float>;

float finiteScalar(const YAML::Node& node) {
    const auto value = node.as<float>();
    if (!std::isfinite(value)) throw std::runtime_error("Placement coordinates must be finite");
    return value;
}

} // namespace

bool placementFits(glm::vec2 center, float radius, std::span<const PlacementFootprint> occupied) {
    return std::none_of(occupied.begin(), occupied.end(), [&](const auto& footprint) {
        const auto offset = center - footprint.center;
        const float spacing = radius + footprint.radius;
        return glm::dot(offset, offset) < spacing * spacing;
    });
}

std::vector<PlacementInstance> scatterPlacement(const PlacementBatch& batch, float footprintRadius,
    std::span<const PlacementFootprint> occupied, const std::function<std::optional<float>(glm::vec2)>& groundHeight) {
    std::vector<PlacementInstance> result;
    const auto count = std::clamp(batch.count, 1, kMaxPlacementBatchSize);
    result.reserve(count);
    std::mt19937 random(batch.seed);
    // Use the same unit interval conversion on every standard library.
    const auto unit = [&] { return static_cast<float>(random() >> 8) / 16777216.0f; };
    const auto tryPlace = [&](glm::vec2 point) {
        if (!placementFits(point, footprintRadius, occupied)) return;
        const float diameter = 2.0f * footprintRadius;
        if (std::any_of(result.begin(), result.end(), [&](const auto& instance) {
                const auto offset = point - glm::vec2(instance.position.x, instance.position.z);
                return glm::dot(offset, offset) < diameter * diameter;
            })) return;
        if (const auto height = groundHeight(point)) {
            result.push_back({{point.x, *height, point.y}, unit() * tau});
        }
    };
    if (count == 1) {
        tryPlace(batch.center);
    } else if (const float radius = batch.radius - footprintRadius; radius >= 0.0f) {
        for (int attempt = 0; attempt < count * 48 && result.size() < static_cast<std::size_t>(count); ++attempt) {
            const float angle = unit() * tau;
            const float distance = radius * std::sqrt(unit());
            tryPlace(batch.center + distance * glm::vec2(std::cos(angle), std::sin(angle)));
        }
    }
    return result;
}

std::vector<PlacementBatch> loadScenePlacements(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("Cannot open placement layout");
    constexpr std::size_t maxBytes = 2 * 1024 * 1024;
    std::string text(maxBytes + 1, '\0');
    file.read(text.data(), static_cast<std::streamsize>(text.size()));
    const auto size = static_cast<std::size_t>(file.gcount());
    if (file.bad() || size > maxBytes) throw std::runtime_error("Placement layout exceeds its file size limit");
    text.resize(size);
    const auto root = YAML::Load(text);
    const auto records = root["batches"];
    if (root["version"].as<int>() != 1 || !records.IsSequence() || records.size() > kMaxPlacementBatches) {
        throw std::runtime_error("Invalid placement layout version or batch list");
    }
    std::vector<PlacementBatch> batches;
    std::size_t instanceCount = 0;
    for (const auto& record : records) {
        PlacementBatch batch;
        const auto model = record["model"].as<std::string>();
        batch.model = std::filesystem::path(std::u8string(model.begin(), model.end()));
        if (batch.model.is_relative()) batch.model = (path.parent_path() / batch.model).lexically_normal();
        const auto center = record["center_xz"];
        const auto instances = record["instances"];
        batch.radius = finiteScalar(record["radius"]);
        batch.scale = finiteScalar(record["scale"]);
        batch.count = record["count"].as<int>();
        batch.seed = record["seed"].as<std::uint32_t>();
        if (model.empty() || !center.IsSequence() || center.size() != 2 ||
            batch.radius < 0.0f || batch.radius > kMaxPlacementRadius ||
            batch.scale < kMinPlacementScale || batch.scale > kMaxPlacementScale ||
            batch.count < 1 || batch.count > kMaxPlacementBatchSize || !instances.IsSequence() ||
            instances.size() > static_cast<std::size_t>(batch.count) ||
            instanceCount + instances.size() > kMaxPlacedModels) {
            throw std::runtime_error("Invalid placement batch settings or instance count");
        }
        batch.center = {finiteScalar(center[0]), finiteScalar(center[1])};
        for (const auto& instance : instances) {
            if (!instance.IsSequence() || instance.size() != 4) throw std::runtime_error("Invalid placement transform");
            batch.instances.push_back({{finiteScalar(instance[0]), finiteScalar(instance[1]),
                finiteScalar(instance[2])}, finiteScalar(instance[3])});
        }
        instanceCount += batch.instances.size();
        batches.push_back(std::move(batch));
    }
    return batches;
}

void saveScenePlacements(const std::filesystem::path& path, std::span<const PlacementBatch> batches) {
    YAML::Emitter yaml;
    yaml.SetFloatPrecision(std::numeric_limits<float>::max_digits10);
    yaml << YAML::BeginMap << YAML::Key << "version" << YAML::Value << 1
        << YAML::Key << "batches" << YAML::Value << YAML::BeginSeq;
    for (const auto& batch : batches) {
        std::error_code error;
        const auto relative = std::filesystem::relative(batch.model, path.parent_path(), error);
        const auto utf8 = (error || relative.empty() ? batch.model : relative).generic_u8string();
        yaml << YAML::BeginMap << YAML::Key << "model" << YAML::Value << std::string(utf8.begin(), utf8.end())
            << YAML::Key << "center_xz" << YAML::Value << YAML::Flow << YAML::BeginSeq
            << batch.center.x << batch.center.y << YAML::EndSeq
            << YAML::Key << "radius" << YAML::Value << batch.radius << YAML::Key << "scale" << YAML::Value << batch.scale
            << YAML::Key << "count" << YAML::Value << batch.count << YAML::Key << "seed" << YAML::Value << batch.seed
            << YAML::Key << "instances" << YAML::Value << YAML::BeginSeq;
        for (const auto& instance : batch.instances) {
            yaml << YAML::Flow << YAML::BeginSeq << instance.position.x << instance.position.y << instance.position.z
                << instance.yaw << YAML::EndSeq;
        }
        yaml << YAML::EndSeq << YAML::EndMap;
    }
    yaml << YAML::EndSeq << YAML::EndMap;
    if (!yaml.good()) throw std::runtime_error(yaml.GetLastError());
    auto temporary = path;
    temporary += ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    try {
        std::ofstream file(temporary, std::ios::binary);
        file << yaml.c_str() << '\n';
        file.close();
        if (!file) throw std::runtime_error("Cannot write placement layout");
        std::filesystem::rename(temporary, path);
    } catch (...) {
        std::error_code error;
        std::filesystem::remove(temporary, error);
        throw;
    }
}

} // namespace VulkCore

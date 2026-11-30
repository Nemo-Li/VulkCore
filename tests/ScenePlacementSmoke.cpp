#include "vulkcore/Terrain/ScenePlacement.hpp"

#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace VulkCore;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void checkPlacement(const fs::path& directory) {
    PlacementBatch batch;
    batch.model = directory / fs::path(u8"\u6a21\u578b/tree.sbfres");
    batch.center = {7.25f, -4.5f};
    batch.radius = 26.0f;
    batch.scale = 1.2f;
    batch.count = 48;
    batch.seed = 913;
    const auto terrain = [](glm::vec2 point) -> std::optional<float> {
        if (point.y > 0.0f) return std::nullopt;
        return point.x * 0.25f;
    };
    constexpr float footprint = 1.1f;
    const std::array obstacles{PlacementFootprint{batch.center, 3.0f}};
    batch.instances = scatterPlacement(batch, footprint, obstacles, terrain);
    require(batch.instances.size() == static_cast<std::size_t>(batch.count), "Valid layout did not place the requested count");
    std::vector<PlacementFootprint> occupied(obstacles.begin(), obstacles.end());
    const auto repeated = scatterPlacement(batch, footprint, obstacles, terrain);
    require(repeated.size() == batch.instances.size(), "Seed was not repeatable");
    for (std::size_t i = 0; i < batch.instances.size(); ++i) {
        const auto& instance = batch.instances[i];
        const glm::vec2 point(instance.position.x, instance.position.z);
        require(terrain(point) == instance.position.y, "An instance floated or was placed in a hole");
        require(glm::distance(point, batch.center) + footprint <= batch.radius, "An instance was outside the range");
        require(placementFits(point, footprint, occupied), "Generated models overlapped");
        occupied.push_back({point, footprint});
        require(repeated[i].position == instance.position && repeated[i].yaw == instance.yaw, "Seed changed a transform");
    }
    require(batch.instances[0].yaw != batch.instances[1].yaw, "Instances were assigned identical yaw");
    const auto layout = directory / "layout.yml";
    saveScenePlacements(layout, std::span(&batch, 1));
    // Exercise replacing an existing save and preserving a manually moved transform.
    batch.instances.back() = {{-6.125f, -1.53125f, -12.6484985f}, 4.62628508f};
    saveScenePlacements(layout, std::span(&batch, 1));
    const auto loaded = loadScenePlacements(layout);
    require(loaded.size() == 1 && loaded[0].model == batch.model && loaded[0].center == batch.center &&
        loaded[0].seed == batch.seed && loaded[0].scale == batch.scale && loaded[0].count == batch.count &&
        loaded[0].radius == batch.radius && loaded[0].instances.size() == batch.instances.size(), "YAML changed the batch settings");
    for (std::size_t i = 0; i < batch.instances.size(); ++i) {
        require(loaded[0].instances[i].position == batch.instances[i].position &&
            loaded[0].instances[i].yaw == batch.instances[i].yaw, "YAML changed a saved transform");
    }
    batch.radius = 0.5f;
    require(scatterPlacement(batch, footprint, {}, terrain).empty(), "A model exceeded the configured range");
    batch.count = 1;
    require(scatterPlacement(batch, footprint, obstacles, terrain).empty(), "Manual placement accepted an overlap");
    const auto single = scatterPlacement(batch, footprint, {}, terrain);
    require(single.size() == 1 && single[0].position.x == batch.center.x && single[0].position.z == batch.center.y,
        "Manual placement snapped away from the requested point");
}
}

int main() {
    const auto directory = fs::temp_directory_path() / ("vulkcore-placement-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ignored;
    try {
        fs::create_directories(directory);
        checkPlacement(directory);
        fs::remove_all(directory, ignored);
        std::cout << "Placement spacing, terrain attachment, deterministic scatter and YAML transforms passed\n";
        return 0;
    } catch (const std::exception& error) {
        fs::remove_all(directory, ignored);
        std::cerr << error.what() << '\n';
        return 1;
    }
}

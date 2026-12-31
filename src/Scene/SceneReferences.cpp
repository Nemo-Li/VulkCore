#include "vulkcore/Scene/SceneSerializer.hpp"

#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace VulkCore {
namespace fs = std::filesystem;
namespace {

struct QuotedField {
    std::size_t start;
    std::size_t length;
    std::string value;
};

std::vector<QuotedField> quotedFields(const std::string& line) {
    std::vector<QuotedField> fields;
    for (std::size_t index = 0; index < line.size(); ++index) {
        if (line[index] != '"') continue;
        const auto start = index++;
        std::string value;
        bool closed = false;
        for (; index < line.size(); ++index) {
            if (line[index] == '"') { closed = true; break; }
            if (line[index] == '\\') {
                if (++index == line.size()) break;
            }
            value += line[index];
        }
        if (!closed) throw std::runtime_error("Unterminated quoted scene field: " + line);
        fields.push_back({start, index - start + 1, std::move(value)});
    }
    return fields;
}

} // namespace

fs::path resolveScenePath(const fs::path& scene, const fs::path& asset, AssetType type) {
    if (asset.empty() || asset.is_absolute()) return asset.lexically_normal();
    std::error_code error;
    const auto relative = fs::absolute(scene.parent_path() / asset).lexically_normal();
    const auto exists = [&](const fs::path& candidate) {
        return (type != AssetType::File && fs::is_directory(candidate, error)) ||
            (type != AssetType::Directory && fs::is_regular_file(candidate, error));
    };
    if (exists(relative)) return relative;
    // Legacy assets may be relative to the working directory.
    const auto working = fs::absolute(asset).lexically_normal();
    return exists(working) ? working : relative;
}

std::string sceneReference(const fs::path& scene, const fs::path& path) {
    if (path.empty()) return {};
    std::error_code error;
    // A sibling reference needs no filesystem lookup, even before the asset exists.
    const auto relative = path.parent_path() == scene.parent_path()
        ? path.filename() : fs::relative(path, scene.parent_path(), error);
    const auto value = (error || relative.empty() ? path : relative).generic_u8string();
    return {value.begin(), value.end()};
}

std::string rewriteSceneReferences(const std::string& input, const ScenePathMapper& map, bool omitRoads) {
    std::istringstream stream(input);
    std::ostringstream result;
    std::string line;
    while (std::getline(stream, line)) {
        std::istringstream tokens(line);
        std::string key;
        tokens >> key;
        if (omitRoads && (key == "terrain_road" || key == "terrain_road_ochre_ratio")) continue;
        const bool placements = key == "scene_placements";
        const bool forest = key == "forest_species";
        const bool model = key == "model_resource_path" || key == "player_model_resource" ||
            key == "mushroom_model_resource" || forest;
        const bool reference = placements || key == "scene_collisions" || model || key == "terrain_resource" || key == "water_resource" ||
            key == "terrain_road_layout" || key == "realtime_effect" || key == "skybox";
        const bool material = key == "material";
        const bool textures = key == "material_textures";
        const bool particle = key == "particle_system_object" || key == "particle_system";
        if (reference || material || textures || particle) {
            auto fields = quotedFields(line);
            if (particle && fields.empty()) {
                result << line << '\n';
                continue;
            }
            const std::size_t first = material ? 1 : 0;
            const std::size_t count = textures ? 2 : 1;
            if (fields.size() != first + count + (forest ? 1 : 0)) {
                throw std::runtime_error("Invalid path fields in scene record: " + key);
            }
            if (key == "particle_system_object") {
                const auto& texture = fields.front();
                std::istringstream suffix(line.substr(texture.start + texture.length));
                std::string mode;
                if (suffix >> mode; mode == "flipbook") continue;
            }
            for (std::size_t index = first + count; index-- > first;) {
                auto& field = fields[index];
                std::ostringstream encoded;
                if (field.value.empty() || (material && field.value == "@embedded")) continue;
                const auto kind = placements ? SceneReferenceKind::Placement :
                    forest ? SceneReferenceKind::Forest : model ? SceneReferenceKind::Model :
                    reference ? SceneReferenceKind::Asset : SceneReferenceKind::Texture;
                encoded << std::quoted(map(kind, field.value));
                line.replace(field.start, field.length, encoded.str());
            }
        }
        result << line << '\n';
    }
    return result.str();
}

} // namespace VulkCore

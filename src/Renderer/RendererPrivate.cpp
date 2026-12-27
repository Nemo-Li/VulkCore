#include "RendererPrivate.hpp"
#include "vulkcore/Utils/SbfresLoader.hpp"

namespace VulkCore::renderer_detail {

bool isModelAssetPath(const std::filesystem::path& path) {
    if (isBfresPath(path)) return !isBfresTextureSidecarPath(path);
    static constexpr std::array<std::string_view, 17> kModelExtensions = {
        ".fbx", ".obj", ".gltf", ".glb", ".dae", ".3ds", ".ply", ".stl",
        ".blend", ".x", ".md5mesh", ".ase", ".lwo", ".lws", ".off", ".x3d",
        ".abc",
    };
    std::string extension = path.extension().string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        }
    );
    return std::find(kModelExtensions.begin(), kModelExtensions.end(), extension) !=
        kModelExtensions.end();
}

bool isSceneResourcePath(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        }
    );
    return extension == ".scene";
}

bool isTextureAssetPath(const std::filesystem::path& path) {
    static constexpr std::array<std::string_view, 10> kTextureExtensions = {
        ".png", ".jpg", ".jpeg", ".bmp", ".tga",
        ".gif", ".hdr", ".exr", ".ktx", ".dds",
    };
    std::string extension = path.extension().string();
    std::transform(
        extension.begin(),
        extension.end(),
        extension.begin(),
        [](unsigned char character) {
            return static_cast<char>(std::tolower(character));
        }
    );
    return std::find(kTextureExtensions.begin(), kTextureExtensions.end(), extension) !=
        kTextureExtensions.end();
}

std::filesystem::path normalizedPath(const std::filesystem::path& path) {
    if (path.empty()) {
        return {};
    }
    std::error_code error;
    const std::filesystem::path absolutePath = path.is_absolute()
        ? path
        : std::filesystem::absolute(path, error);
    return (error ? path : absolutePath).lexically_normal();
}

bool pathsEqual(const std::filesystem::path& left, const std::filesystem::path& right) {
    return normalizedPath(left) == normalizedPath(right);
}

std::filesystem::path locateAssetsDirectory() {
    const std::filesystem::path candidates[] = {
        std::filesystem::current_path() / "assets",
        std::filesystem::current_path().parent_path() / "assets",
        std::filesystem::path(kConfigPath).parent_path() / "assets",
    };
    for (const std::filesystem::path& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::is_directory(candidate, error)) {
            return candidate;
        }
    }
    return std::filesystem::current_path() / "assets";
}

const char* materialBlendModeLabel(MaterialData::BlendMode mode) {
    switch (mode) {
    case MaterialData::BlendMode::Opaque:
        return "Opaque";
    case MaterialData::BlendMode::AlphaBlend:
        return "Alpha blend";
    case MaterialData::BlendMode::Additive:
        return "Additive";
    case MaterialData::BlendMode::Multiply:
        return "Multiply";
    }
    return "Opaque";
}

bool findInheritedMaterialOverride(
    const ModelNode& node,
    std::uint32_t targetNodeId,
    std::int32_t inherited,
    std::int32_t& result
) {
    if (node.materialOverride >= 0) {
        inherited = node.materialOverride;
    }
    if (node.nodeId == targetNodeId) {
        result = inherited;
        return true;
    }
    for (const ModelNode& child : node.children) {
        if (findInheritedMaterialOverride(child, targetNodeId, inherited, result)) {
            return true;
        }
    }
    return false;
}

bool findInheritedRenderEnabled(
    const ModelNode& node,
    std::uint32_t targetNodeId,
    bool inherited,
    bool& result
) {
    const bool effectiveEnabled = inherited && node.renderEnabled;
    if (node.nodeId == targetNodeId) {
        result = effectiveEnabled;
        return true;
    }
    for (const ModelNode& child : node.children) {
        if (findInheritedRenderEnabled(child, targetNodeId, effectiveEnabled, result)) {
            return true;
        }
    }
    return false;
}


std::size_t countModelNodes(const ModelNode& node) {
    std::size_t count = 1;
    for (const ModelNode& child : node.children) {
        count += countModelNodes(child);
    }
    return count;
}

std::size_t countMeshNodes(const ModelNode& node) {
    std::size_t count = node.meshCount > 0 ? 1 : 0;
    for (const ModelNode& child : node.children) {
        count += countMeshNodes(child);
    }
    return count;
}



} // namespace VulkCore::renderer_detail

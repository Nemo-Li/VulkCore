#pragma once

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace VulkCore {

struct BrowserModel {
    struct Entry {
        std::filesystem::path path;
        bool directory = false;
    };
    struct DropZone {
        std::filesystem::path directory;
        float left, top, right, bottom;
        bool contains(double x, double y) const {
            return x >= left && x < right && y >= top && y < bottom;
        }
    };
    struct Transfer {
        std::filesystem::path source, directory;
        bool move = false;
    };
    std::filesystem::path root, directory, selected, dragged;
    std::filesystem::path pendingModelImport, pendingTrash;
    std::vector<Entry> entries;
    std::vector<DropZone> dropZones;
    std::vector<Transfer> transfers;
    std::chrono::steady_clock::time_point nextScan{};
    std::array<char, 256> folderName{};
    std::string status;
    bool open = true;
    bool reloadPreview = false;

    void initialize(const std::filesystem::path& rootPath);
    bool queueDrop(std::vector<std::filesystem::path>& paths, double x, double y);
    void transferFiles();
    bool trash(const std::function<void(const std::filesystem::path&)>& moveToTrash);
    void createFolder(std::string_view text);
    void scan();
};

} // namespace VulkCore

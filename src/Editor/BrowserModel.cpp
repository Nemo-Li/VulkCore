#include "vulkcore/Editor/BrowserModel.hpp"
#include <algorithm>
#include <utility>

namespace VulkCore {
namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

bool within(const fs::path& root, const fs::path& path) {
    const auto mismatch = std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    return mismatch.first == root.end();
}

bool managedDirectory(const fs::path& root, const fs::path& path) {
    std::error_code error;
    const auto canonical = fs::canonical(path, error);
    return !error && canonical == path && within(root, canonical) && fs::is_directory(canonical, error);
}

void requireUnused(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found) return;
    if (error) throw fs::filesystem_error("Could not check destination", path, error);
    throw std::runtime_error("Already exists: " + utf8(path.filename()));
}

} // namespace

void BrowserModel::initialize(const std::filesystem::path& rootPath) {
    auto& browser = *this;
    browser.root = browser.directory = rootPath;
    try {
        fs::create_directories(rootPath);
        if (!fs::is_directory(fs::symlink_status(rootPath))) {
            throw std::runtime_error("The resource path must be a directory.");
        }
        browser.root = browser.directory = fs::canonical(rootPath);
    } catch (const std::exception& error) {
        browser.status = error.what();
    }
}

bool BrowserModel::queueDrop(std::vector<fs::path>& paths, double x, double y) {
    if (!open) return false;
    for (auto zone = dropZones.rbegin(); zone != dropZones.rend(); ++zone) {
        if (!zone->contains(x, y)) continue;
        for (auto& path : paths) transfers.push_back({std::move(path), zone->directory, false});
        return true;
    }
    return false;
}

void BrowserModel::transferFiles() {
    auto& browser = *this;
    if (browser.transfers.empty()) return;
    const auto queued = std::exchange(browser.transfers, {});
    browser.status.clear();
    std::size_t complete = 0;
    for (const auto& transfer : queued) {
        try {
            if (!managedDirectory(browser.root, transfer.directory)) {
                throw std::runtime_error("The destination folder is no longer available.");
            }
            if (!fs::is_regular_file(fs::symlink_status(transfer.source))) {
                throw std::runtime_error("Drop regular files to import or move them.");
            }
            if (transfer.move && !managedDirectory(browser.root, transfer.source.parent_path())) {
                throw std::runtime_error("The source folder is no longer available.");
            }
            const auto destination = transfer.directory / transfer.source.filename();
            requireUnused(destination);
            // Copy without replacement, then remove the original only after a successful copy.
            fs::copy_file(transfer.source, destination);
            if (transfer.move) {
                std::error_code error;
                fs::remove(transfer.source, error);
                if (error) throw fs::filesystem_error("Copied file but could not remove original", transfer.source, error);
            }
            ++complete;
        } catch (const std::exception& error) {
            if (!browser.status.empty()) browser.status += '\n';
            browser.status += error.what();
        }
    }
    if (complete != 0) {
        const auto message = std::to_string(complete) + " file(s) transferred.";
        browser.status = browser.status.empty() ? message : message + "\n" + browser.status;
        if (!browser.selected.empty()) browser.reloadPreview = true;
    }
    scan();
}

bool BrowserModel::trash(const std::function<void(const fs::path&)>& moveToTrash) {
    auto& browser = *this;
    const auto path = std::exchange(browser.pendingTrash, {});
    if (path.empty()) return false;
    bool moved = false;

    try {
        if (!managedDirectory(browser.root, path.parent_path()) ||
            !fs::is_regular_file(fs::symlink_status(path))) {
            throw std::runtime_error("The selected resource file is no longer available.");
        }
        moveToTrash(path);
        if (browser.selected == path) browser.selected.clear();
        moved = true;
        browser.reloadPreview = true;
        browser.status = "Moved " + utf8(path.filename()) + " to the Trash.";
    } catch (const std::exception& error) {
        browser.status = "Could not move " + utf8(path.filename()) + " to the Trash: " + error.what();
    }
    scan();
    return moved;
}

void BrowserModel::scan() {
    auto& browser = *this;
    browser.entries.clear();
    browser.nextScan = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    if (!managedDirectory(browser.root, browser.directory)) browser.directory = browser.root;
    try {
        if (!managedDirectory(browser.root, browser.directory)) {
            throw std::runtime_error("Cannot access the resource folder: " + utf8(browser.root));
        }
        for (const auto& entry : fs::directory_iterator(browser.directory)) {
            const auto type = entry.symlink_status();
            if (fs::is_directory(type) || fs::is_regular_file(type)) {
                browser.entries.push_back({entry.path(), fs::is_directory(type)});
            }
        }
    } catch (const std::exception& error) {
        browser.status = error.what();
    }
    std::sort(browser.entries.begin(), browser.entries.end(), [](const auto& a, const auto& b) {
        if (a.directory != b.directory) return a.directory;
        return a.path < b.path;
    });
    if (!browser.selected.empty() && std::none_of(browser.entries.begin(), browser.entries.end(),
            [&](const auto& entry) { return entry.path == browser.selected; })) {
        browser.selected.clear();
        browser.reloadPreview = true;
    }
}

void BrowserModel::createFolder(std::string_view text) {
    auto& browser = *this;
    const fs::path name(std::u8string(text.begin(), text.end()));
    if (name.empty() || name != name.filename() || name == "." || name == ".." ||
        text.find_first_of("/\\:<>\"|?*") != std::string_view::npos ||
        text.front() == ' ' || text.back() == ' ' || text.back() == '.') {
        throw std::runtime_error("Enter a valid folder name.");
    }
    if (!managedDirectory(browser.root, browser.directory)) {
        throw std::runtime_error("The current folder is unavailable.");
    }
    const auto folder = browser.directory / name;
    requireUnused(folder);
    if (!fs::create_directory(folder)) throw std::runtime_error("Could not create the folder.");
    status.clear();
    scan();
}

} // namespace VulkCore

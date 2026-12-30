#include "EffectEditorView.hpp"

#include <filesystem>
#include <windows.h>
#include <shellapi.h>

namespace VulkCore {

bool launchEffectEditor() {
    const std::filesystem::path directory = VULKCORE_EFFECT_EDITOR_DIR;
    const auto launcher = directory / "start.cmd";
    const auto result = ShellExecuteW(GetActiveWindow(), L"open", launcher.c_str(),
        nullptr, directory.c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

} // namespace VulkCore

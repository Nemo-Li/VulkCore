#pragma once

#include "vulkcore/Platform/Window.hpp"

#include <memory>

namespace VulkCore {

#ifdef _WIN32
bool launchEffectEditor();
#else
class EffectEditorView {
public:
    explicit EffectEditorView(Window* window);
    ~EffectEditorView();

    EffectEditorView(const EffectEditorView&) = delete;
    EffectEditorView& operator=(const EffectEditorView&) = delete;

    bool show(float x, float y, float width, float height);
    void hide();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
#endif

} // namespace VulkCore

#pragma once

#include "item_editor.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace Rml {
class Context;
class ElementDocument;
}

namespace nw::toolset {

// This is a change-triggered presentation transform, not a frame path. It
// copies the bounded ItemEditor snapshot into the shape consumed by RML and
// holds that storage for the data model's lifetime.
class ItemEditorDataModel {
public:
    using Dispatch = std::function<bool(std::string_view command,
        std::span<const int32_t> arguments,
        std::string& diagnostic)>;

    ItemEditorDataModel();
    ~ItemEditorDataModel();

    ItemEditorDataModel(const ItemEditorDataModel&) = delete;
    ItemEditorDataModel& operator=(const ItemEditorDataModel&) = delete;

    bool initialize(Rml::Context& context, Dispatch dispatch);
    void refresh(ItemEditorAppearanceInput input);
    // One displayed external root consumes a validated owned Appearance batch.
    // Only a new identity/publication/revision/diagnostic copies rows. While
    // installed, native refresh cannot replace it; read-only roots navigate
    // copied colors locally while editable roots dispatch server commands.
    void refresh_external(ItemEditorAppearanceInput input, uint64_t publication, std::string_view diagnostic,
        bool editable = false, uint64_t revision = 0);
    void release_external();
    [[nodiscard]] bool external() const noexcept;
    // Queues the retained model field for focus after RML has materialized the
    // refreshed document. No active model field leaves the request unchanged.
    void request_model_focus();
    bool apply_pending_focus(Rml::ElementDocument* document);
    void shutdown();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace nw::toolset

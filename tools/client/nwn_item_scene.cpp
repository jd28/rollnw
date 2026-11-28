#include "nwn_item_scene.hpp"

#include "nwn_preview_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {

bool build_nwn_item_scenes(const BrowserSession& session, const NwnItemAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/item-scene] world {} sequence {} owners {} output {}", assets.previews.context.world,
        assets.previews.context.sequence, assets.previews.objects.size(), output.size());
    try {
        if (!validate_workbench_item_previews(assets.previews, error)) { return false; }
        require_with_context(output.size() == assets.previews.objects.size(), "Item scene capacity differs from source batch");
        require_with_context(assets.previews.context.world == assets.model_assets.index.scope.world,
            "Item preview source differs from acquisition world");
        if (!validate_nwn_preview_assets_published(session, kernel::resman(), assets.model_assets, error)) { return false; }
        std::vector<uint32_t> mannequin_indices, ordinary_indices;
        std::vector<ObjectVisualState> mannequins, ordinary;
        for (size_t i = 0; i < assets.previews.objects.size(); ++i) {
            const auto& object = assets.previews.objects[i];
            if (object.mannequin) {
                mannequin_indices.push_back(uint32_t(i));
                mannequins.push_back(object.visual);
            } else {
                ordinary_indices.push_back(uint32_t(i));
                ordinary.push_back(object.visual);
            }
        }
        require_with_context(mannequin_indices == assets.mannequins && assets.bindings.size() == mannequins.size(),
            "Item preview mannequin mapping differs from acquired batch");
        for (size_t i = 0; i < mannequin_indices.size(); ++i) {
            const auto& object = assets.previews.objects[mannequin_indices[i]];
            const auto& binding = assets.bindings[i];
            const auto& source = object.display;
            const auto& display = binding.display;
            ERRARE("[client/item-scene] mannequin owner {} binding {} rig '{}'", object.visual.owner.to_ull(), i, std::string_view{binding.model});
            require_with_context(binding.selection.appearance == object.visual.appearance
                    && binding.selection.body_variant == object.visual.body_variant
                    && display.models == source.models && display.error == source.error
                    && display.wing_tail_scale == source.wing_tail_scale && display.helmet_scale == source.helmet_scale
                    && display.hand_item_scale == source.hand_item_scale && display.humanoid == source.humanoid
                    && display.hand_item_visible == source.hand_item_visible && !binding.model.empty()
                    && std::ranges::find(source.models, binding.model) != source.models.end(),
                "Item preview rig binding differs from received setup");
        }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> body_scenes(mannequins.size()), item_scenes(ordinary.size());
        const render::viewer::PreviewSceneLoadOptions options{.visual_render_mode = ObjectVisualRenderMode::toolset};
        if (!render::viewer::build_creature_visual_scenes(resources, mannequins, assets.bindings, body_scenes, error, options)
            || !render::viewer::build_item_visual_scenes(resources, ordinary, item_scenes, error, options)) { return false; }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> staged(output.size());
        for (size_t i = 0; i < mannequin_indices.size(); ++i) {
            staged[mannequin_indices[i]] = std::move(body_scenes[i]);
        }
        for (size_t i = 0; i < ordinary_indices.size(); ++i) {
            staged[ordinary_indices[i]] = std::move(item_scenes[i]);
        }
        for (size_t i = 0; i < staged.size(); ++i) {
            staged[i]->external_object_identities = true;
            staged[i]->owns_root_object = false;
            staged[i]->active_object = assets.previews.objects[i].visual.owner;
        }
        std::ranges::move(staged, output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

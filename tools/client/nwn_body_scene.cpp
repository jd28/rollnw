#include "nwn_body_scene.hpp"

#include "nwn_preview_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/render/viewer/preview_model_animation.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {

bool build_nwn_body_scenes(const BrowserSession& session, const NwnBodyAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/body-scene] world {} sequence {} owners {} output {}", assets.previews.context.world,
        assets.previews.context.sequence, assets.previews.objects.size(), output.size());
    try {
        if (!validate_workbench_body_previews(assets.previews, error)) { return false; }
        require_with_context(output.size() == assets.previews.objects.size() && output.size() == assets.bindings.size(),
            "Body preview scene capacity differs from source batch");
        const auto& graph = assets.model_assets;
        require_with_context(assets.previews.context.world == graph.index.scope.world, "Body preview source differs from acquisition world");
        if (!validate_nwn_preview_assets_published(session, kernel::resman(), graph, error)) { return false; }
        std::vector<ObjectVisualState> visuals;
        visuals.reserve(assets.previews.objects.size());
        for (const auto& object : assets.previews.objects) {
            auto& visual = visuals.emplace_back();
            visual.owner = object.owner;
            visual.appearance = object.selection.appearance;
            visual.body_variant = object.selection.body_variant;
            visual.base_plt_colors = object.colors;
            visual.base_plt_color_mask = object.palette_mask;
            visual.models.reserve(object.models.size());
            for (const auto& model : object.models) {
                visual.models.push_back({.model = Resref{model.model}, .plt_texture = Resref{model.plt_texture}, .attach_to = Resref{model.attach_to}, .attach_from = Resref{model.attach_from}, .kind = model.kind, .slot = model.slot, .part = model.part, .source_part = model.source_part, .model_part = model.model_part, .flags = model.flags});
            }
        }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> staged(visuals.size());
        if (!render::viewer::build_creature_visual_scenes(resources, visuals, assets.bindings, staged, error,
                {.visual_render_mode = ObjectVisualRenderMode::toolset})) { return false; }
        for (size_t i = 0; i < staged.size(); ++i) {
            staged[i]->external_object_identities = true;
            staged[i]->owns_root_object = false;
            staged[i]->active_object = assets.previews.objects[i].owner;
            // Area handoff preserves playback instead of bootstrapping a new
            // ViewerSession. Initialize this new body once before it is moved.
            (void)render::viewer::prime_scene_hold_animation(*staged[i]);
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

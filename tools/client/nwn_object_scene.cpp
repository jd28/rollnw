#include "nwn_object_scene.hpp"

#include "nwn_preview_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {

bool build_nwn_object_scenes(const BrowserSession& session, const NwnObjectAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/object-scene] world {} sequence {} owners {} output {}", assets.previews.context.world,
        assets.previews.context.sequence, assets.previews.objects.size(), output.size());
    try {
        if (!validate_workbench_object_previews(assets.previews, error)) { return false; }
        require_with_context(output.size() == assets.previews.objects.size(), "Object scene capacity differs from source batch");
        require_with_context(assets.previews.context.world == assets.model_assets.index.scope.world,
            "Object preview source differs from acquisition world");
        if (!validate_nwn_preview_assets_published(session, kernel::resman(), assets.model_assets, error)) {
            error = error_with_context(error);
            return false;
        }
        std::vector<uint32_t> creature_indices, static_indices;
        std::vector<ObjectVisualState> creatures, statics;
        for (size_t i = 0; i < assets.previews.objects.size(); ++i) {
            const auto& object = assets.previews.objects[i];
            const auto type = object.visual.owner.type;
            ERRARE("[client/object-scene] row {} owner {} available {}", i, object.visual.owner.to_ull(), object.available);
            require_with_context(object.available, "Object preview requires resolved visual or toolset helper data");
            require_with_context(type == ObjectType::creature || type == ObjectType::door
                    || type == ObjectType::placeable || type == ObjectType::waypoint,
                "Object preview requires its Item, helper or Encounter composition path");
            if (type == ObjectType::creature) {
                creature_indices.push_back(uint32_t(i));
                creatures.push_back(object.visual);
            } else {
                static_indices.push_back(uint32_t(i));
                statics.push_back(object.visual);
            }
        }
        require_with_context(creature_indices == assets.creatures && assets.bindings.size() == creatures.size(),
            "Object preview rig mapping differs from acquired batch");
        for (size_t i = 0; i < creature_indices.size(); ++i) {
            const auto& object = assets.previews.objects[creature_indices[i]];
            const auto& binding = assets.bindings[i];
            const auto& source = object.display;
            const auto& display = binding.display;
            ERRARE("[client/object-scene] owner {} binding {} rig '{}'", object.visual.owner.to_ull(), i, std::string_view{binding.model});
            require_with_context(binding.selection.appearance == object.visual.appearance
                    && binding.selection.body_variant == object.visual.body_variant
                    && display.models == source.models && display.error == source.error
                    && display.wing_tail_scale == source.wing_tail_scale && display.helmet_scale == source.helmet_scale
                    && display.hand_item_scale == source.hand_item_scale && display.humanoid == source.humanoid
                    && display.hand_item_visible == source.hand_item_visible && !binding.model.empty()
                    && std::ranges::find(source.models, binding.model) != source.models.end(),
                "Object preview rig binding differs from received setup");
        }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> creature_scenes(creatures.size()), static_scenes(statics.size());
        const render::viewer::PreviewSceneLoadOptions options{.visual_render_mode = ObjectVisualRenderMode::toolset};
        if (!render::viewer::build_static_object_visual_scenes(resources, statics, static_scenes, error, options)
            || !render::viewer::build_creature_visual_scenes(resources, creatures, assets.bindings, creature_scenes, error, options)) {
            error = error_with_context(error);
            return false;
        }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> staged(output.size());
        for (size_t i = 0; i < creature_indices.size(); ++i) {
            staged[creature_indices[i]] = std::move(creature_scenes[i]);
        }
        for (size_t i = 0; i < static_indices.size(); ++i) {
            staged[static_indices[i]] = std::move(static_scenes[i]);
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

bool build_nwn_gallery_scene(const BrowserSession& session, const WorkbenchGalleryPreviews& input,
    const NwnObjectAssets& assets, render::viewer::PreviewRenderResources& resources,
    std::unique_ptr<render::viewer::PreviewScene>& output, std::string& error)
{
    ERRARE("[client/gallery-scene] world {} sequence {} owner {} entries {}", input.previews.context.world,
        input.previews.context.sequence, input.owner.to_ull(), input.entries.size());
    try {
        if (!validate_workbench_gallery_previews(input, error)) { return false; }
        std::vector<std::unique_ptr<render::viewer::PreviewScene>> children(input.previews.objects.size());
        if (children.empty()) {
            require_with_context(assets.previews.objects.empty(), "Empty gallery has acquired children");
            require_with_context(session.phase == BrowserPhase::ready && input.previews.context.world == session.dependencies.world,
                "Gallery requires its ready server incarnation");
        } else {
            const auto& acquired = assets.previews;
            const auto& source = input.previews;
            require_with_context(source.context == acquired.context && source.scope == acquired.scope
                    && source.generation == acquired.generation && source.manifest_subscription == acquired.manifest_subscription
                    && source.catalogue_generation == acquired.catalogue_generation && source.objects.size() == acquired.objects.size(),
                "Gallery source differs from acquired context");
            for (size_t i = 0; i < source.objects.size(); ++i) {
                const auto owner = source.objects[i].visual.owner;
                require_with_context(owner.type == ObjectType::creature && owner == acquired.objects[i].visual.owner,
                    "Gallery requires matching acquired Creature children");
            }
            if (!build_nwn_object_scenes(session, assets, resources, children, error)) { return false; }
        }
        std::unique_ptr<render::viewer::PreviewScene> staged;
        if (!render::viewer::compose_creature_gallery_scenes(std::move(children), staged, error)) { return false; }
        staged->active_object = input.owner;
        if (!input.diagnostic.empty() || !input.prepared) {
            staged->source_load_events.push_back({render::viewer::PreviewLoadEventSeverity::warning, "gallery_preparation",
                input.diagnostic.empty() ? "Gallery sources have not been prepared" : input.diagnostic});
        }
        for (size_t i = 0; i < input.entries.size(); ++i) {
            const auto& entry = input.entries[i];
            if (!entry.diagnostic.empty() || entry.object == UINT32_MAX) {
                staged->source_load_events.push_back({render::viewer::PreviewLoadEventSeverity::warning, "gallery_source",
                    fmt::format("Gallery row {} '{}' (child {}): {}", i, entry.source.view(), entry.child.to_ull(),
                        entry.diagnostic.empty() ? "Source is unavailable" : entry.diagnostic)});
            }
        }
        if (input.prepared && input.total > input.entries.size()) {
            staged->source_load_events.push_back({render::viewer::PreviewLoadEventSeverity::warning, "gallery_limit",
                fmt::format("Gallery has {} sources; preview contains the first {}", input.total, input.entries.size())});
        }
        staged->rebuild_load_report(fmt::format("Gallery {}", input.owner.to_ull()), "gallery");
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_nwn_helper_scenes(const BrowserSession& session, const NwnHelperAssets& assets,
    render::viewer::PreviewRenderResources& resources,
    std::span<std::unique_ptr<render::viewer::PreviewScene>> output, std::string& error)
{
    ERRARE("[client/helper-scene] world {} sequence {} owners {} output {}", assets.previews.context.world,
        assets.previews.context.sequence, assets.previews.objects.size(), output.size());
    try {
        if (!validate_workbench_helper_previews(assets.previews, error)) { return false; }
        require_with_context(output.size() == assets.previews.objects.size(), "Helper scene capacity differs from source batch");
        require_with_context(assets.previews.context.world == assets.model_assets.index.scope.world,
            "Helper preview source differs from acquisition world");
        if (!validate_nwn_preview_assets_published(session, kernel::resman(), assets.model_assets, error)) {
            error = error_with_context(error);
            return false;
        }
        std::vector<render::viewer::PreparedHelperVisual> rows;
        rows.reserve(assets.previews.objects.size());
        for (const auto& helper : assets.previews.objects) {
            rows.push_back({helper.owner, helper.model.view(), helper.diagnostic, helper.position,
                helper.sound, helper.appearance, helper.available});
        }
        return render::viewer::build_helper_visual_scenes(resources, rows, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

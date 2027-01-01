#include "gameplay_input.hpp"
#include "play_preview_inventory.hpp"
#include "play_preview_view.hpp"
#include "renderer.hpp"
#include "runtime_input.hpp"
#include "shell_controller.hpp"

#include <fmt/format.h>
#include <nw/log.hpp>

namespace nw::toolset {

void reset_play_preview_input(PlayPreviewState& preview, RuntimeInputState& input) noexcept
{
    preview.fixed_step = {};
    preview.locate_items = false;
    preview.hovered_item = ObjectHandle{};
    preview.hovered_item_name.clear();
    reset_runtime_pending_input(input);
}

void stop_play_preview(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, ShellController& shell)
{
    if (preview.visuals_attached
        || (preview.browser && preview.placement_pending())
        || preview.session.active()) {
        if (!renderer.end_toolset_preview_visuals()) {
            shell.append_output("error", "Failed to remove play-preview visuals");
        }
    }
    preview.inventory_visible = false;
    preview.inventory_dirty = true;
    preview.pending_item.reset();
    preview.pending_visibility.reset();
    preview.pending_sounds.clear();
    preview.pending_heal = 0;
    preview.inventory_actor = ObjectHandle{};
    preview.inventory_selection = ObjectHandle{};
    preview.inventory_rows = {};
    preview.inventory_page = 0;
    reset_play_quickbar(preview);
    preview.active_spells.clear();
    sync_play_preview_inventory(preview);
    preview.visuals_attached = false;
    nw::toolset::stop_toolset_preview(preview.session);
    preview.pending_actor = {};
    preview.pending_spawn_ray.reset();
    preview.browser.reset();
    preview.area = nw::ObjectHandle{};
    preview.module_generation = 0;
    preview.tab_id.clear();
    preview.placement_diagnostic.clear();
    reset_play_preview_input(preview, input);
}

PlayPreviewStartResult start_play_preview_from_ray(ClientRenderer& renderer,
    PlayPreviewState& preview, RuntimeInputState& input, ShellController& shell,
    const ClientViewportRay& ray)
{
    if (!preview.placement_pending()) return {};

    const nw::toolset::PreviewSessionStartInput start_input{
        .area = preview.area,
        .actor = preview.pending_actor,
        .spawn_ray = {
            .origin = ray.origin,
            .displacement = ray.displacement,
        },
        .camera = {.yaw = play_preview_yaw(ray)},
        .spawn_source = nw::toolset::PreviewSessionStartInput::SpawnSource::navigation_ray,
    };
    const auto started = nw::toolset::start_toolset_preview(
        preview.session, start_input);
    if (!started.ok()) {
        const std::string diagnostic = started.diagnostic.empty()
            ? "Play-preview startup failed"
            : started.diagnostic;
        preview.placement_diagnostic = diagnostic;
        return {.status = PlayPreviewStartStatus::spawn_failed, .message = diagnostic};
    }

    const std::array actors{started.actor};
    if (!renderer.begin_toolset_preview_visuals(
            actors,
            nw::toolset::toolset_preview_door_visual_states(
                preview.session),
            preview.session.camera(), toolset_preview_item_world(preview.session))) {
        stop_play_preview(renderer, preview, input, shell);
        return {.status = PlayPreviewStartStatus::visuals_failed, .message = "Failed to attach play-preview actor visuals"};
    }

    preview.pending_actor = {};
    preview.placement_diagnostic.clear();
    preview.visuals_attached = true;
    reset_play_preview_input(preview, input);
    return {.status = PlayPreviewStartStatus::started, .message = started.stats.movement_disabled ? fmt::format("Play preview started with {} navigation polygons; this creature's authored movement rate is NOMOVE", started.stats.navigation_polygon_count) : fmt::format("Play preview started with {} navigation polygons", started.stats.navigation_polygon_count)};
}

void arm_play_preview(PlayPreviewState& preview, RuntimeInputState& input, Resource actor,
    ObjectHandle area, uint64_t module_generation, std::string_view tab_id)
{
    preview.pending_actor = actor;
    preview.pending_spawn_ray.reset();
    preview.area = area;
    preview.module_generation = module_generation;
    preview.tab_id = tab_id;
    preview.placement_diagnostic.clear();
    reset_play_preview_input(preview, input);
}

PreviewStatus update_play_preview_frame(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, ShellController& shell, double frame_seconds, PcSourceEligibility eligibility)
{
    if (!preview.session.active()) { return PreviewStatus::idle; }
    PreviewInputSample frame_sample{};
    const auto input_status = acquire_gameplay_frame_sample(
        input, frame_seconds, eligibility, frame_sample);
    preview.locate_items = frame_sample.locate_items;
    if (preview.pending_item && preview.inventory_actor == preview.session.actor()) {
        // A button press supplies one command to the same fixed tick as world
        // clicks. It remains pending across zero-tick render frames.
        frame_sample.flags &= ~preview_input_cancel;
        if (!set_preview_item_action(frame_sample, *preview.pending_item)) {
            LOG_F(INFO, "[inventory] Item selection is invalid or stale.");
            preview.pending_item.reset();
        }
    }
    const auto fixed_stats = input_status == PreviewStatus::ok
        ? build_gameplay_tick_batch(input, preview.fixed_step,
              frame_seconds, frame_sample, preview.tick_inputs)
        : PreviewFixedStepStats{.status = input_status};
    if (fixed_stats.status != PreviewStatus::ok) {
        shell.append_output("error",
            "Play-preview input sampling failed");
        stop_play_preview(renderer, preview, input, shell);
        return PreviewStatus::invalid_input;
    } else if (fixed_stats.tick_count > 0) {
        preview.pending_item.reset();
        auto tick_stats = tick_toolset_preview(
            preview.session,
            std::span{preview.tick_inputs}.first(
                fixed_stats.tick_count),
            preview.spatial_rows,
            preview.locomotion_rows);
        const bool tick_ok
            = tick_stats.status == PreviewStatus::ok;
        if (tick_ok) { preview.active_spells = std::move(tick_stats.active_spells); }
        if (tick_stats.ability_damage > 0) {
            LOG_F(INFO, "[ability] Spell hit for {} damage.", tick_stats.ability_damage);
        }
        if (tick_stats.action_result.status != PreviewItemStatus::none) {
            const auto status = tick_stats.action_result.status;
            if (toolset_preview_action_state(preview.session).kind == gameplay::ActionKind::use_ability) {
                if (tick_stats.action_result.healed > 0) { LOG_F(INFO, "[ability] Restored {} HP.", tick_stats.action_result.healed); }
                if (status == PreviewItemStatus::full_health) { LOG_F(INFO, "[ability] Target is already at full health."); }
                if (status == PreviewItemStatus::rejected) { LOG_F(INFO, "[ability] The cast failed or was interrupted."); }
            } else if (tick_stats.action_result.healed > 0) {
                preview.pending_heal = tick_stats.action_result.healed;
            } else if (status != PreviewItemStatus::accepted && status != PreviewItemStatus::applied
                && status != PreviewItemStatus::cancelled) {
                LOG_F(INFO, "[inventory] {}", preview_item_message(tick_stats.action_result));
            }
            preview.inventory_dirty = true;
        }
        if (tick_ok && preview.pending_visibility) {
            auto& change = *preview.pending_visibility;
            if (change.actor == preview.session.actor()) {
                gameplay::set_equipment_visibility({&change, 1});
            }
            if (change.applied) {
                tick_stats.action_result.changed = tick_stats.action_result.equipment_changed = true;
            } else {
                LOG_F(INFO, "[inventory] Cannot change visibility for that item.");
            }
            preview.pending_visibility.reset();
            preview.inventory_dirty = true;
        }
        const auto items = toolset_preview_item_world(preview.session);
        const bool items_ok = (!tick_stats.action_result.changed && items.containers.empty())
            || (tick_ok && renderer.update_toolset_preview_items(items, tick_stats.action_result));
        const std::array actions{toolset_preview_action_state(preview.session)};
        const bool visual_ok = tick_ok
            && items_ok
            && renderer.update_toolset_preview_visuals(
                std::span{preview.spatial_rows}.first(
                    tick_stats.output_count),
                std::span{preview.locomotion_rows}.first(
                    tick_stats.output_count),
                actions, tick_stats.visual_cues, tick_stats.effect_visuals, preview.pending_sounds,
                toolset_preview_door_visual_states(
                    preview.session),
                preview.session.camera());
        const auto navigation_debug
            = toolset_preview_navigation_debug(
                preview.session);
        const bool navigation_debug_ok = !navigation_debug.enabled
            || renderer.update_toolset_preview_navigation_debug(
                navigation_debug);
        if (!tick_ok || !visual_ok || !navigation_debug_ok) {
            shell.append_output("error",
                !tick_ok         ? "Play-preview simulation failed"
                    : !visual_ok ? "Failed to update play-preview visuals"
                                 : "Failed to update navigation debug geometry");
            stop_play_preview(renderer, preview, input, shell);
            return PreviewStatus::invalid_input;
        }
    }
    return PreviewStatus::ok;
}

void apply_play_preview_pointer_action(ClientRenderer& renderer, PlayPreviewState& preview,
    RuntimeInputState& input, glm::vec2 point, ClientViewportRect viewport)
{
    clear_preview_pointer_action(
        input.pending);
    preview.pending_item.reset();
    if (preview.quickbar.targeting) {
        if (targeted_ground_radius(preview.quickbar) > 0.f) {
            target_quickbar_ability(preview, nw::ObjectHandle{}, renderer.viewer_area_surface_point(point.x, point.y, viewport));
        } else {
            target_quickbar_ability(preview, renderer.pick_live_area_object(point.x, point.y, viewport));
        }
        return;
    }
    const auto item = renderer.update_viewer_area_hover(point, viewport);
    if (item.type == ObjectType::placeable) {
        preview.session.queue_loot({.target = item, .kind = server::SimCommandKind::interact_placeable});
        return;
    }
    if (item.type == ObjectType::item) {
        (void)set_preview_item_action(input.pending, {item});
        return;
    }
    const auto door_hit
        = acquire_runtime_door_hit(renderer,
            point,
            viewport,
            toolset_preview_door_handles(
                preview.session));
    const auto door_states
        = toolset_preview_door_visual_states(
            preview.session);
    const bool door_requires_interaction = door_hit
        && preview_door_requires_interaction(
            door_states, door_hit->door_index);
    PcPointerAction action;
    if (door_requires_interaction) {
        action.door_interactable = true;
        action.door_index = door_hit->door_index;
        action.door_bounds_min = door_hit->bounds_min;
        action.door_bounds_max = door_hit->bounds_max;
    } else if (const auto ray
        = acquire_runtime_viewport_ray(renderer,
            point,
            viewport)) {
        const std::array projection_inputs{
            nw::nav::NavRayProjectionInput{
                .origin = ray->origin,
                .displacement = ray->displacement,
            },
        };
        std::array<nw::nav::NavRayProjectionResult, 1> projected{};
        project_toolset_preview_rays(
            preview.session,
            projection_inputs,
            projected);
        if (projected[0].status == nw::nav::NavStatus::ok) {
            action.navigation_projected = true;
            action.navigation_position = projected[0].position;
        }
    }
    (void)apply_pc_pointer_actions({&action, 1}, {&input.pending, 1});
}

void toggle_play_preview_navigation_debug(ClientRenderer& renderer, PlayPreviewState& preview, ShellController& shell)
{
    const bool enabled
        = !toolset_preview_navigation_debug(
            preview.session)
               .enabled;
    const auto status
        = set_toolset_preview_navigation_debug(
            preview.session, enabled);
    const bool render_ok = status == PreviewStatus::ok
        && renderer.update_toolset_preview_navigation_debug(
            toolset_preview_navigation_debug(
                preview.session));
    shell.append_output(
        render_ok ? "info" : "error",
        render_ok
            ? (enabled
                      ? "Navigation debug enabled"
                      : "Navigation debug disabled")
            : "Failed to update navigation debug geometry");
}

const char* play_preview_pointer_cursor(ClientRenderer& renderer, const PlayPreviewState& preview,
    glm::vec2 point, ClientViewportRect viewport)
{
    if (preview.placement_pending()) { return "cross"; }
    if (preview.hovered_item.type == ObjectType::item) { return "game_pickup"; }
    if (preview.hovered_item.type == ObjectType::placeable) { return "game_use"; }
    const auto door_hit = acquire_runtime_door_hit(renderer, point, viewport, toolset_preview_door_handles(preview.session));
    if (door_hit && preview_door_requires_interaction(toolset_preview_door_visual_states(preview.session), door_hit->door_index)) {
        return "game_door";
    }
    return renderer.viewer_area_surface_point(point.x, point.y, viewport) ? "game_walk" : "game_default";
}

} // namespace nw::toolset

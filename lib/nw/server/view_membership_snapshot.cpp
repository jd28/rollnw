#include "view_protocol_internal.hpp"

#include <numeric>

namespace nw::server {
namespace {
using namespace view_wire;

struct Counts {
    size_t objects = 0, models = 0, lights = 0, overlays = 0, points = 0, spawns = 0, sounds = 0;
};
template <typename Rows>
const ViewToolsetObject* overlay(const Rows& source, uint32_t index)
{
    const auto found = std::ranges::lower_bound(source.toolset.objects, index, {}, &ViewToolsetObject::object);
    return found != source.toolset.objects.end() && found->object == index ? &*found : nullptr;
}
template <typename Rows>
void count_rows(const Rows& source, std::span<const uint32_t> indices, Counts& count)
{
    count.objects += indices.size();
    for (auto index : indices) {
        count.models += source.objects[index].models.count;
        count.lights += source.objects[index].lights.count;
        if (const auto* row = overlay(source, index)) {
            ++count.overlays;
            count.points += row->points.count;
            count.spawns += row->spawns.count;
            count.sounds += row->sound != UINT32_MAX;
        }
    }
}
template <typename T>
void reserve_rows(std::vector<T>& output, size_t count, Budget& budget)
{
    budget.add(count * sizeof(T));
    output.reserve(count);
    budget.add((output.capacity() - count) * sizeof(T));
}
void reserve_rows(ViewObjectRows& output, const Counts& count, Budget& budget)
{
    require_with_context(count.objects <= view_objects_limit && count.models <= view_models_limit
            && count.lights <= view_models_limit && count.points <= view_points_limit
            && count.spawns <= view_points_limit - count.points,
        "Membership result exceeds display row limits");
    budget.add(sizeof(output));
    reserve_rows(output.objects, count.objects, budget);
    reserve_rows(output.models, count.models, budget);
    reserve_rows(output.lights, count.lights, budget);
    reserve_rows(output.toolset.objects, count.overlays, budget);
    reserve_rows(output.toolset.points, count.points, budget);
    reserve_rows(output.toolset.spawns, count.spawns, budget);
    reserve_rows(output.toolset.sounds, count.sounds, budget);
}
template <typename T>
ViewRange append_rows(std::vector<T>& output, const std::vector<T>& source, ViewRange range)
{
    const ViewRange result{static_cast<uint32_t>(output.size()), range.count};
    const auto rows = std::span{source}.subspan(range.first, range.count);
    output.insert(output.end(), rows.begin(), rows.end());
    return result;
}
template <typename Rows>
void append_objects(const Rows& source, std::span<const uint32_t> indices, ViewObjectRows& output, Budget& budget)
{
    for (auto index : indices) {
        const auto& prior = source.objects[index];
        const auto destination = static_cast<uint32_t>(output.objects.size());
        budget.add(prior.hold_animation.size() + 1);
        auto& row = output.objects.emplace_back(prior);
        budget.add(row.hold_animation.capacity() - row.hold_animation.size());
        row.models = {static_cast<uint32_t>(output.models.size()), prior.models.count};
        for (const auto& source_model : std::span{source.models}.subspan(prior.models.first, prior.models.count)) {
            const auto length = source_model.model.size() + source_model.plt_texture.size() + source_model.attach_to.size() + source_model.attach_from.size();
            budget.add(length + 4);
            const auto& model = output.models.emplace_back(source_model);
            budget.add(model.model.capacity() + model.plt_texture.capacity() + model.attach_to.capacity() + model.attach_from.capacity() - length);
        }
        row.lights = append_rows(output.lights, source.lights, prior.lights);
        if (const auto* selected = overlay(source, index)) {
            budget.add(selected->visual_error.size() + 1);
            auto& target = output.toolset.objects.emplace_back(*selected);
            budget.add(target.visual_error.capacity() - target.visual_error.size());
            target.object = destination;
            target.points = append_rows(output.toolset.points, source.toolset.points, selected->points);
            target.spawns = append_rows(output.toolset.spawns, source.toolset.spawns, selected->spawns);
            if (selected->sound != UINT32_MAX) {
                target.sound = static_cast<uint32_t>(output.toolset.sounds.size());
                output.toolset.sounds.push_back(source.toolset.sounds[selected->sound]);
            }
        }
    }
}
} // namespace

bool prepare_area_membership_deltas(std::span<const AreaMembershipDelta> input,
    std::span<const AreaViewSnapshot> installed, std::span<ViewObjectRows> output, std::string& error)
{
    ERRARE("[view/membership] prepare input={} installed={} output={}", input.size(), installed.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == installed.size() && input.size() == output.size() && input.size() <= view_batch_limit,
            "Invalid membership application batch capacity");
        Budget wire{0, view_bytes_limit}, decoded{0, view_bytes_limit}, staged_bytes{0, view_bytes_limit};
        std::array<ViewObjectRows, view_batch_limit> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& delta = input[i];
            const auto& prior = installed[i];
            ERRARE("[view/membership] row={} area={} baseline={} installed={} next={}", i, delta.area.to_ull(), delta.baseline, prior.context.sequence, delta.context.sequence);
            Writer validation{{}, {0, view_bytes_limit, &wire}, {0, view_bytes_limit, &decoded}, true};
            validation.owned.add(sizeof(delta));
            write(validation, delta); // Sizing/validation only; no encoded buffer allocation.
            require_with_context(prior.context.world == delta.context.world && prior.context.subscription == delta.context.subscription
                    && prior.context.sequence == delta.baseline && prior.view.area == delta.area,
                "Membership delta baseline differs from installed snapshot");
            validate_object_rows(prior.view);
            if (!delta.tiles.empty()) { validate_tile_delta_grid(delta.tiles, prior.view); }
            std::array<uint32_t, view_objects_limit> survivors;
            size_t count = 0, removed = 0;
            for (uint32_t n = 0; n < prior.view.objects.size(); ++n) {
                if (std::ranges::binary_search(delta.removed, prior.view.objects[n].object.to_ull(), {}, &ObjectHandle::to_ull)) {
                    ++removed;
                } else {
                    survivors[count++] = n;
                }
            }
            require_with_context(removed == delta.removed.size(), "Membership removal is absent from installed snapshot");
            for (const auto& row : delta.inserted.objects) {
                require_with_context(std::ranges::find(prior.view.objects, row.object, &ViewObject::object) == prior.view.objects.end(),
                    "Membership insertion is already present in installed snapshot");
            }
            std::array<uint32_t, area_membership_delta_rows_limit> inserted;
            std::iota(inserted.begin(), inserted.end(), 0u);
            const auto kept = std::span{survivors}.first(count);
            const auto added = std::span{inserted}.first(delta.inserted.objects.size());
            Counts sizes;
            count_rows(prior.view, kept, sizes);
            count_rows(delta.inserted, added, sizes);
            reserve_rows(staged[i], sizes, staged_bytes);
            append_objects(prior.view, kept, staged[i], staged_bytes);
            append_objects(delta.inserted, added, staged[i], staged_bytes);
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool apply_area_membership_deltas(std::span<const AreaMembershipDelta> input,
    std::span<AreaViewSnapshot> output, std::string& error)
{
    ERRARE("[view/membership] apply input={} output={}", input.size(), output.size());
    std::array<ViewObjectRows, view_batch_limit> staged;
    if (input.size() > staged.size()) {
        error = error_with_context("Membership application batch exceeds limit");
        return false;
    }
    if (!prepare_area_membership_deltas(input, output, std::span{staged}.first(input.size()), error)) { return false; }
    for (size_t i = 0; i < output.size(); ++i) {
        auto& view = output[i].view;
        if (!view.interaction_flags.empty() && view.interaction_flags.size() == view.objects.size()) {
            std::vector<uint8_t> next_flags;
            next_flags.reserve(staged[i].objects.size());
            for (const auto& row : staged[i].objects) {
                const auto it = std::ranges::find(view.objects, row.object, &ViewObject::object);
                if (it != view.objects.end()) {
                    const size_t prior_index = static_cast<size_t>(it - view.objects.begin());
                    next_flags.push_back(view.interaction_flags[prior_index]);
                } else {
                    const uint8_t def = (row.object.type == ObjectType::door
                                            || row.object.type == ObjectType::item
                                            || row.object.type == ObjectType::creature)
                        ? object_interact_usable
                        : uint8_t{0};
                    next_flags.push_back(def);
                }
            }
            view.interaction_flags.swap(next_flags);
        } else {
            view.interaction_flags.clear();
        }
        // The staged order is survivors followed by insertions. Compact
        // existing names in the same order and never reuse a removed name.
        if (!view.item_names.empty()) {
            size_t read = 0, kept = 0;
            for (const auto& row : view.objects) {
                if (row.object.type != ObjectType::item) { continue; }
                if (!std::ranges::binary_search(input[i].removed, row.object.to_ull(), {}, &ObjectHandle::to_ull)) {
                    if (read != kept) { view.item_names[kept] = std::move(view.item_names[read]); }
                    ++kept;
                }
                ++read;
            }
            view.item_names.resize(kept);
            for (const auto& row : input[i].inserted.objects) {
                if (row.object.type == ObjectType::item) { view.item_names.emplace_back("Item"); }
            }
        }
        view.objects.swap(staged[i].objects);
        view.models.swap(staged[i].models);
        view.lights.swap(staged[i].lights);
        std::swap(view.toolset, staged[i].toolset);
        for (const auto& row : input[i].tiles) {
            view.tiles[row.index] = row.tile;
        }
        output[i].context = input[i].context;
    }
    return true;
}

} // namespace nw::server

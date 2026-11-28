#include "smalls_object_properties.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/CreatureClasses.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {

std::string_view CreatureClassPresentationSnapshot::text_view(PropertyTextSlice slice) const noexcept
{
    if (slice.offset > text.size() || slice.length > text.size() - slice.offset) { return {}; }
    return std::string_view{text}.substr(slice.offset, slice.length);
}

bool build_creature_class_presentations(smalls::Runtime& runtime,
    std::span<const CreatureClassState> input,
    std::span<CreatureClassPresentationSnapshot> output, std::string& error)
{
    ERRARE("[client/classes] present owners={} output={}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size(), "Class presentation capacity mismatch");
        if (!validate_creature_classes(input, error)) { return false; }
        std::vector<int32_t> ids;
        for (const auto& state : input) {
            for (const auto& row : state.rows) {
                ids.push_back(row.class_id);
            }
        }
        std::vector<CreatureClassRule> rules(ids.size());
        if (!runtime.profile_class_rules(ids, rules, error)) { return false; }
        std::vector<CreatureClassPresentationSnapshot> staged(input.size());
        size_t rule_index = 0, bytes = staged.size() * sizeof(CreatureClassPresentationSnapshot);
        for (size_t i = 0; i < input.size(); ++i) {
            auto& snapshot = staged[i];
            snapshot.object = input[i].owner;
            snapshot.rows.reserve(input[i].rows.size());
            for (const auto& row : input[i].rows) {
                const auto& rule = rules[rule_index++];
                ERRARE("[client/classes] owner={} slot={} id={} level={} minimum={} maximum={}",
                    snapshot.object.to_ull(), row.slot, row.class_id, row.level, rule.minimum_level, rule.maximum_level);
                require_with_context(row.level >= rule.minimum_level && row.level <= rule.maximum_level, "Class level is outside profile bounds");
                const PropertyTextSlice label{static_cast<uint32_t>(snapshot.text.size()), static_cast<uint32_t>(rule.label.size())};
                snapshot.text += rule.label;
                snapshot.rows.push_back({row.slot, row.level, rule.minimum_level, rule.maximum_level, label});
            }
            require_with_context(snapshot.rows.capacity() <= (creature_class_bytes_limit - bytes) / sizeof(CreatureClassPresentationRow),
                "Class presentation storage exceeds limit");
            bytes += snapshot.rows.capacity() * sizeof(CreatureClassPresentationRow);
            require_with_context(snapshot.text.capacity() < creature_class_bytes_limit - bytes, "Class presentation text exceeds limit");
            bytes += snapshot.text.capacity() + 1;
            snapshot.status = ObjectDetailsStatus::ready;
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void build_creature_class_presentation(smalls::Runtime& runtime,
    ObjectHandle active_object, CreatureClassPresentationSnapshot& output)
{
    output = {};
    output.object = active_object;
    CreatureClassState state;
    std::string error;
    if (!runtime.profile_creature_classes({&active_object, 1}, {&state, 1}, error)) {
        const auto* object = kernel::objects().get_object_base(active_object);
        output.status = active_object.type == ObjectType::creature && object && object->handle() == active_object
            ? ObjectDetailsStatus::invalid_data
            : ObjectDetailsStatus::invalid_object;
        output.diagnostic = std::move(error);
    } else if (!build_creature_class_presentations(runtime, {&state, 1}, {&output, 1}, error)) {
        output.status = ObjectDetailsStatus::invalid_data;
        output.diagnostic = std::move(error);
    }
}

bool build_readonly_class_presentations(std::span<const NamedInspection> input,
    std::span<CreatureClassPresentationSnapshot> output, std::string& error)
{
    ERRARE("[client/classes] read-only owners {} output {}", input.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == output.size(), "Class presentation capacity mismatch");
        if (!validate_named_inspections(input, error)) { return false; }
        std::vector<CreatureClassPresentationSnapshot> staged(input.size());
        size_t bytes = staged.size() * sizeof(CreatureClassPresentationSnapshot);
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[client/classes] owner {} view '{}'", source.selection.object.to_ull(), std::string_view{source.selection.view});
            require_with_context(source.selection.object.type == ObjectType::creature, "Classes widget requires a Creature");
            auto& next = staged[i];
            next.object = source.selection.object;
            next.read_only = true;
            next.rows.reserve(source.rows.size());
            for (const auto& row : source.rows) {
                require_with_context(row.group == source.rows.front().group, "Classes widget cannot represent multiple groups");
                const PropertyTextSlice label{static_cast<uint32_t>(next.text.size()), static_cast<uint32_t>(row.label.size())};
                next.text += row.label;
                const PropertyTextSlice value{static_cast<uint32_t>(next.text.size()), static_cast<uint32_t>(row.value.size())};
                next.text += row.value;
                next.rows.push_back({.label = label, .value = value});
            }
            require_with_context(next.rows.capacity() <= (creature_class_bytes_limit - bytes) / sizeof(CreatureClassPresentationRow),
                "Class presentation storage exceeds limit");
            bytes += next.rows.capacity() * sizeof(CreatureClassPresentationRow);
            require_with_context(next.text.capacity() < creature_class_bytes_limit - bytes, "Class presentation text exceeds limit");
            bytes += next.text.capacity() + 1;
            next.status = ObjectDetailsStatus::ready;
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

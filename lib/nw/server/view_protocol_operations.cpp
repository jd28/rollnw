#include "view_protocol_internal.hpp"

#include <cctype>

namespace nw::server {
using namespace view_wire;

static_assert(size_t(AreaTileField::invalid) == 11, "Review durable tile field limits when native storage changes");

namespace view_wire {
bool operation_owner_type(ObjectType owner, ObjectType restriction)
{
    return restriction == ObjectType::invalid || owner == restriction
        || (restriction == ObjectType::creature && owner == ObjectType::player);
}

void write(Writer& w, const PropsetAssignmentValues& values)
{
    w.rows(values.integers);
    for (auto value : values.integers) {
        w.i32(value);
    }
    w.rows(values.reals);
    for (auto value : values.reals) {
        w.f32(value);
    }
    w.rows(values.booleans);
    for (auto value : values.booleans) {
        require_with_context(value <= 1, "Invalid workspace operation boolean");
        w.u8(value);
    }
}

void read(Reader& r, PropsetAssignmentValues& values)
{
    r.rows(values.integers, propset_assignment_elements_limit, 4, [&](auto& value) { value = r.i32(); });
    r.rows(values.reals, propset_assignment_elements_limit - values.integers.size(), 4, [&](auto& value) { value = r.f32(); });
    r.rows(values.booleans, propset_assignment_elements_limit - values.integers.size() - values.reals.size(), 1,
        [&](auto& value) { value = r.boolean(); });
}

void write(Writer& w, const WorkspaceObjectOperations& value)
{
    for (const auto* values : {&value.before, &value.after, &value.dependencies.expected}) {
        require_with_context(values->resources.empty(), "Element operations do not accept resource columns");
    }
    ERRARE("[server/operation-wire] profile='{}' owners={} primitive_groups={} localized={} strrefs={}",
        std::string_view{value.profile}, value.owners.size(), value.primitives.size(), value.localized.size(), value.strrefs.size());
    require_with_context(!value.profile.empty() && value.profile.size() <= 256
            && ((value.profile.front() >= 'a' && value.profile.front() <= 'z') || value.profile.front() == '_')
            && std::ranges::all_of(value.profile, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }),
        "Invalid workspace operation profile root");
    require_with_context(!value.owners.empty() && value.owners.size() <= smalls::propset_snapshot_objects_limit,
        "Workspace operations require 1..16 owners");
    require_with_context(value.primitive_fields.size() <= smalls::propset_snapshot_fields_limit
            && value.primitives.size() <= smalls::propset_snapshot_fields_limit
            && value.text_fields.size() <= object_locstring_batch_limit
            && value.localized.size() <= object_locstring_batch_limit
            && value.strrefs.size() <= object_locstring_batch_limit - value.localized.size()
            && value.strings.size() <= object_locstring_batch_limit - value.localized.size() - value.strrefs.size(),
        "Workspace operation field/selector limit exceeded");
    require_with_context(value.elements.size() <= propset_assignment_elements_limit,
        "Workspace operations exceed 16384 primitive elements");
    require_with_context(value.spatial.size() <= object_spatial_slots_limit, "Workspace spatial operation limit exceeded");
    require_with_context(!value.primitives.empty() || !value.localized.empty() || !value.strrefs.empty() || !value.strings.empty() || !value.spatial.empty() || !value.spawns.empty() || !value.variables.empty() || !value.placements.empty() || !value.tiles.empty() || !value.memberships.empty() || !value.arrays.empty() || !value.records.empty(),
        "Empty workspace operation record");
    const bool arrays = !value.arrays.empty();
    const auto& dependencies = value.dependencies;
    const bool reads = !dependencies.fields.empty();
    const bool records = !value.records.empty();
    require_with_context(records || value.record_fields.empty(), "Unused workspace record descriptors");
    require_with_context(!records || (value.placements.empty() && value.tiles.empty() && value.memberships.empty()),
        "Records cannot mix with exclusive operation families");
    require_with_context(!reads || (!arrays && value.placements.empty() && value.tiles.empty() && value.memberships.empty()),
        "Dependencies cannot mix with exclusive operation families");
    require_with_context(dependencies.fields.size() <= smalls::propset_snapshot_fields_limit - value.primitives.size()
            && dependencies.elements.size() <= propset_assignment_elements_limit - value.elements.size(),
        "Workspace dependencies exceed combined field/element limits");
    require_with_context(reads || dependencies == WorkspaceReadDependencies{}, "Unused workspace dependency columns");
    const auto& before = value.before;
    const auto& after = value.after;
    require_with_context(before.integers.size() <= value.elements.size()
            && before.reals.size() <= value.elements.size() - before.integers.size()
            && before.booleans.size() == value.elements.size() - before.integers.size() - before.reals.size()
            && before.integers.size() == after.integers.size() && before.reals.size() == after.reals.size()
            && before.booleans.size() == after.booleans.size(),
        "Workspace operation primitive columns do not match selected elements");

    w.u32(0x504f4e52); // RNOP
    w.integer(1, 2);
    w.integer(0, 2);
    w.string(value.profile, 256);
    std::array<std::string, smalls::propset_snapshot_objects_limit> paths;
    std::array<bool, smalls::propset_snapshot_objects_limit> used_owners{};
    std::array<bool, smalls::propset_snapshot_fields_limit> used_primitives{};
    std::array<bool, object_locstring_batch_limit> used_texts{};
    w.rows(value.owners);
    for (size_t i = 0; i < value.owners.size(); ++i) {
        const auto& owner = value.owners[i];
        ERRARE("[server/operation-wire] owner={} path='{}' type={}", i, std::string_view{owner.path}, uint32_t(owner.type));
        paths[i] = detail::workspace_path_key(owner.path);
        require_with_context(placed_type(owner.type)
                || (owner.uuid.is_nil() && (owner.type == ObjectType::area || owner.type == ObjectType::module)),
            "Invalid workspace operation durable owner type/UUID");
        for (size_t j = 0; j < i; ++j) {
            if (paths[i] != paths[j]) { continue; }
            require_with_context(owner.path == value.owners[j].path, "Inconsistent workspace operation path spelling");
            require_with_context(owner.uuid != value.owners[j].uuid, "Repeated workspace operation durable owner");
        }
        w.string(owner.path, 1024);
        w.u8(static_cast<uint8_t>(owner.type));
        for (auto byte : owner.uuid.as_bytes()) {
            w.u8(std::to_integer<uint8_t>(byte));
        }
    }
    w.rows(value.primitive_fields);
    for (size_t i = 0; i < value.primitive_fields.size(); ++i) {
        const auto& field = value.primitive_fields[i];
        ERRARE("[server/operation-wire] primitive descriptor={} schema='{}' field='{}'", i,
            std::string_view{field.schema}, std::string_view{field.field.name});
        require_with_context(!field.schema.empty() && uint32_t(field.object_type) <= uint32_t(ObjectType::player),
            "Invalid workspace primitive schema/restriction");
        require_with_context((arrays && field.field.shape == smalls::PropsetFieldShape::dynamic_array)
                || (field.field.shape != smalls::PropsetFieldShape::dynamic_array && field.field.extent > 0),
            "Dynamic workspace descriptors require whole-array operations");
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.primitive_fields[j];
            if (field.schema != prior.schema) { continue; }
            require_with_context(field.field.name != prior.field.name, "Repeated workspace primitive descriptor");
            require_with_context(field.object_type == prior.object_type, "Inconsistent workspace primitive schema restriction");
        }
        w.string(field.schema, 256);
        w.u8(static_cast<uint8_t>(field.object_type));
        write(w, field.field);
    }
    w.rows(value.text_fields);
    for (size_t i = 0; i < value.text_fields.size(); ++i) {
        const auto& field = value.text_fields[i];
        const auto& declaration = field.declaration;
        ERRARE("[server/operation-wire] text descriptor={} name='{}' storage={} schema='{}' field='{}'", i,
            std::string_view{declaration.name}, uint32_t(declaration.storage), std::string_view{declaration.schema}, std::string_view{declaration.field});
        require_with_context(!declaration.name.empty() && uint32_t(field.object_type) <= uint32_t(ObjectType::player),
            "Invalid workspace text declaration/restriction");
        const bool propset = is_propset_text_storage(declaration.storage);
        const bool native_named = is_native_named_text_storage(declaration.storage);
        require_with_context(declaration.storage >= ObjectTextStorage::object_name && declaration.storage <= ObjectTextStorage::module_script,
            "Invalid workspace text storage");
        require_with_context(propset ? !declaration.schema.empty() && !declaration.field.empty()
                : native_named       ? declaration.schema.empty() && !declaration.field.empty()
                                     : declaration.schema.empty() && declaration.field.empty(),
            "Workspace text declaration has invalid schema/member names");
        const auto native_type = (declaration.storage == ObjectTextStorage::object_name || declaration.storage == ObjectTextStorage::object_tag
                                     || declaration.storage == ObjectTextStorage::object_comment)
            ? ObjectType::invalid
            : (declaration.storage == ObjectTextStorage::area_name || declaration.storage == ObjectTextStorage::area_script)
            ? ObjectType::area
            : ObjectType::module;
        require_with_context(propset || field.object_type == native_type,
            "Workspace native text declaration has invalid owner restriction");
        if (native_named) {
            uint32_t native_index = 0;
            require_with_context(resolve_native_string_field(declaration.storage, declaration.field, native_index),
                "Workspace native text declaration names an unknown field");
        }
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.text_fields[j];
            require_with_context(declaration.name != prior.declaration.name, "Repeated workspace text declaration");
            require_with_context(declaration.storage != prior.declaration.storage || declaration.schema != prior.declaration.schema
                    || declaration.field != prior.declaration.field,
                "Repeated workspace text destination");
            if (propset && declaration.schema == prior.declaration.schema) {
                require_with_context(field.object_type == prior.object_type, "Inconsistent workspace text schema restriction");
            }
        }
        for (const auto& primitive : value.primitive_fields) {
            if (!propset || declaration.schema != primitive.schema) { continue; }
            require_with_context(declaration.field != primitive.field.name && field.object_type == primitive.object_type,
                "Conflicting workspace primitive/text descriptors");
        }
        w.string(declaration.name, 256);
        w.u8(static_cast<uint8_t>(declaration.storage));
        w.u8(static_cast<uint8_t>(field.object_type));
        w.string(declaration.schema, 256);
        w.string(declaration.field, 256);
    }

    size_t indices = 0, integers = 0, reals = 0, booleans = 0;
    w.rows(value.primitives);
    for (size_t i = 0; i < value.primitives.size(); ++i) {
        const auto& group = value.primitives[i];
        ERRARE("[server/operation-wire] primitive group={} owner={} field={} count={}", i, group.owner, group.field, group.count);
        require_with_context(group.owner < value.owners.size() && group.field < value.primitive_fields.size(),
            "Workspace primitive group selects an unknown owner/descriptor");
        const auto& descriptor = value.primitive_fields[group.field];
        require_with_context(operation_owner_type(value.owners[group.owner].type, descriptor.object_type),
            "Workspace primitive owner differs from its schema restriction");
        require_with_context(group.count > 0 && group.count <= value.elements.size() - indices,
            "Invalid workspace primitive group element count");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(group.owner != value.primitives[j].owner || group.field != value.primitives[j].field,
                "Repeated workspace primitive group");
        }
        for (size_t j = 0; j < group.count; ++j) {
            const auto element = value.elements[indices + j];
            ERRARE("[server/operation-wire] primitive group={} element={}", i, element);
            require_with_context(element < descriptor.field.extent && (!j || value.elements[indices + j - 1] < element),
                "Workspace primitive indices must be unique ascending and within the field extent");
        }
        indices += group.count;
        const auto changed_values = [&](const auto& expected, const auto& desired, size_t& cursor) {
            require_with_context(group.count <= expected.size() - cursor, "Workspace primitive group exceeds its value column");
            for (size_t j = 0; j < group.count; ++j) {
                ERRARE("[server/operation-wire] primitive group={} value={}", i, j);
                if constexpr (std::is_same_v<typename std::remove_cvref_t<decltype(expected)>::value_type, float>) {
                    require_with_context(std::bit_cast<uint32_t>(expected[cursor + j]) != std::bit_cast<uint32_t>(desired[cursor + j]),
                        "Unchanged workspace primitive slot");
                } else {
                    require_with_context(expected[cursor + j] != desired[cursor + j], "Unchanged workspace primitive slot");
                }
            }
            cursor += group.count;
        };
        if (descriptor.field.primitive == smalls::PropsetPrimitive::integer) {
            changed_values(before.integers, after.integers, integers);
        } else if (descriptor.field.primitive == smalls::PropsetPrimitive::real) {
            changed_values(before.reals, after.reals, reals);
        } else {
            require_with_context(descriptor.field.primitive == smalls::PropsetPrimitive::boolean,
                "Scalar primitive operations do not support ResRef");
            changed_values(before.booleans, after.booleans, booleans);
        }
        used_owners[group.owner] = true;
        used_primitives[group.field] = true;
        w.u32(group.owner);
        w.u32(group.field);
        w.u32(group.count);
    }
    require_with_context(indices == value.elements.size() && integers == before.integers.size()
            && reals == before.reals.size() && booleans == before.booleans.size(),
        "Unused workspace primitive elements/values");
    w.rows(value.elements);
    for (auto element : value.elements) {
        w.u32(element);
    }
    write(w, before);
    write(w, after);

    const auto text_target = [&](uint32_t owner, uint32_t field, bool plain = false) {
        require_with_context(owner < value.owners.size() && field < value.text_fields.size(),
            "Workspace text operation selects an unknown owner/descriptor");
        require_with_context(operation_owner_type(value.owners[owner].type, value.text_fields[field].object_type),
            "Workspace text owner differs from its declaration restriction");
        const auto storage = value.text_fields[field].declaration.storage;
        require_with_context(plain == is_plain_text_storage(storage),
            "Workspace text operation storage differs from its value partition");
        used_owners[owner] = true;
        used_texts[field] = true;
        w.u32(owner);
        w.u32(field);
    };
    w.rows(value.localized);
    size_t expected_bytes = value.localized.size() * sizeof(LocalizedTextAssignment) + value.strrefs.size() * sizeof(StrrefAssignment)
        + value.strings.size() * sizeof(StringAssignment);
    size_t desired_bytes = expected_bytes;
    for (size_t i = 0; i < value.localized.size(); ++i) {
        const auto& row = value.localized[i];
        ERRARE("[server/operation-wire] localized={} owner={} field={} translation={}", i, row.owner, row.field, row.translation);
        text_target(row.owner, row.field);
        const auto [language, feminine] = Language::to_base_id(row.translation);
        require_with_context(row.translation != UINT32_MAX && !Language::to_string(language).empty()
                && (!feminine || Language::has_feminine(language)) && Language::to_runtime_id(language, feminine) == row.translation,
            "Invalid workspace localized translation selector");
        require_with_context((row.expected_present || row.expected.empty()) && (row.desired_present || row.desired.empty()),
            "Absent workspace translation must contain empty bytes");
        require_with_context(row.expected_present != row.desired_present || row.expected != row.desired,
            "Unchanged workspace localized slot");
        require_with_context(row.expected.size() <= object_locstring_text_limit && row.desired.size() <= object_locstring_text_limit,
            "Workspace localized values exceed 16 KiB");
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.localized[j];
            require_with_context(row.owner != prior.owner || row.field != prior.field || row.translation != prior.translation,
                "Repeated workspace localized slot");
        }
        expected_bytes += std::max(row.expected.size(), std::string{}.capacity()) + 1;
        desired_bytes += std::max(row.desired.size(), std::string{}.capacity()) + 1;
        require_with_context(expected_bytes <= object_locstring_bytes_limit && desired_bytes <= object_locstring_bytes_limit,
            "Workspace text values exceed 1 MiB per side");
        w.u32(row.translation);
        w.boolean(row.expected_present);
        w.boolean(row.desired_present);
        w.string(row.expected, object_locstring_text_limit);
        w.string(row.desired, object_locstring_text_limit);
    }
    w.rows(value.strrefs);
    for (size_t i = 0; i < value.strrefs.size(); ++i) {
        const auto& row = value.strrefs[i];
        ERRARE("[server/operation-wire] strref={} owner={} field={}", i, row.owner, row.field);
        text_target(row.owner, row.field);
        require_with_context(row.expected != row.desired, "Unchanged workspace StrRef slot");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.strrefs[j].owner || row.field != value.strrefs[j].field,
                "Repeated workspace StrRef slot");
        }
        w.u32(row.expected);
        w.u32(row.desired);
    }
    w.rows(value.strings);
    for (size_t i = 0; i < value.strings.size(); ++i) {
        const auto& row = value.strings[i];
        ERRARE("[server/operation-wire] plain string={} owner={} field={}", i, row.owner, row.field);
        text_target(row.owner, row.field, true);
        require_with_context(row.expected != row.desired, "Unchanged workspace plain-string slot");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.strings[j].owner || row.field != value.strings[j].field,
                "Repeated workspace plain-string slot");
        }
        expected_bytes += std::max(row.expected.size(), std::string{}.capacity()) + 1;
        desired_bytes += std::max(row.desired.size(), std::string{}.capacity()) + 1;
        require_with_context(expected_bytes <= object_locstring_bytes_limit && desired_bytes <= object_locstring_bytes_limit,
            "Workspace text values exceed 1 MiB per side");
        w.string(row.expected, object_locstring_text_limit);
        w.string(row.desired, object_locstring_text_limit);
    }
    w.rows(value.spatial);
    for (size_t i = 0; i < value.spatial.size(); ++i) {
        const auto& row = value.spatial[i];
        ERRARE("[server/operation-wire] spatial={} owner={} field={}", i, row.owner, uint32_t(row.field));
        require_with_context(row.owner < value.owners.size() && uint32_t(row.field) <= uint32_t(ObjectSpatialField::scale),
            "Invalid workspace spatial target");
        require_with_context(placed_type(value.owners[row.owner].type), "Workspace spatial owner must be a placed object type");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.spatial[j].owner || row.field != value.spatial[j].field,
                "Repeated workspace spatial slot");
        }
        bool changed = false;
        for (int component = 0; component < 3; ++component) {
            changed |= std::bit_cast<uint32_t>(row.expected[component]) != std::bit_cast<uint32_t>(row.desired[component]);
            require_with_context(row.field != ObjectSpatialField::scale || (row.expected[component] > 0 && row.desired[component] > 0),
                "Workspace spatial scale must be strictly positive");
        }
        require_with_context(changed, "Unchanged workspace spatial slot");
        used_owners[row.owner] = true;
        w.u32(row.owner);
        w.u8(static_cast<uint8_t>(row.field));
        w.vector(row.expected);
        w.vector(row.desired);
    }
    require_with_context(value.spawns.size() <= object_spawn_owners_limit, "Workspace spawn owner limit exceeded");
    w.rows(value.spawns);
    for (size_t i = 0; i < value.spawns.size(); ++i) {
        const auto& row = value.spawns[i];
        ERRARE("[server/operation-wire] spawn={} owner={}", i, row.owner);
        require_with_context(row.owner < value.owners.size() && placed_type(value.owners[row.owner].type), "Invalid workspace spawn owner");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.spawns[j].owner, "Repeated workspace spawn owner");
        }
        require_with_context(row.expected.size() <= object_spawn_points_limit && row.desired.size() <= object_spawn_points_limit, "Workspace spawn point limit exceeded");
        bool changed = row.expected.size() != row.desired.size();
        if (!changed) {
            for (size_t point = 0; point < row.expected.size(); ++point) {
                for (int component = 0; component < 3; ++component) {
                    changed |= std::bit_cast<uint32_t>(row.expected[point].position[component]) != std::bit_cast<uint32_t>(row.desired[point].position[component]);
                }
                changed |= std::bit_cast<uint32_t>(row.expected[point].orientation) != std::bit_cast<uint32_t>(row.desired[point].orientation);
            }
        }
        require_with_context(changed, "Unchanged workspace spawn array");
        used_owners[row.owner] = true;
        w.u32(row.owner);
        for (const auto* side : {&row.expected, &row.desired}) {
            w.rows(*side);
            for (const auto& point : *side) {
                w.vector(point.position);
                w.f32(point.orientation);
            }
        }
    }
    require_with_context(value.variables.size() <= scalar_variable_page_limit, "Workspace variable slot limit exceeded");
    w.rows(value.variables);
    size_t variable_bytes = value.variables.size() * sizeof(WorkspaceVariableOperation);
    for (size_t i = 0; i < value.variables.size(); ++i) {
        const auto& row = value.variables[i];
        const auto& var_before = row.values.expected;
        const auto& var_after = row.values.desired;
        ERRARE("[server/operation-wire] variable={} owner={} name='{}'", i, row.owner, std::string_view(var_before.name));
        require_with_context(row.owner < value.owners.size(), "Invalid workspace variable owner");
        require_with_context(var_before.name == var_after.name && var_before.type == var_after.type
                && var_before.type >= ScalarVariableType::integer && var_before.type <= ScalarVariableType::string,
            "Invalid workspace variable slot identity");
        require_with_context(row.values.expected_present != row.values.desired_present || var_before != var_after, "Unchanged workspace variable slot");
        for (size_t j = 0; j < i; ++j) {
            const auto& prior = value.variables[j];
            require_with_context(row.owner != prior.owner || var_before.name != prior.values.expected.name || var_before.type != prior.values.expected.type,
                "Repeated workspace variable slot");
        }
        variable_bytes += 2 * (std::max(var_before.name.size(), std::string{}.capacity()) + 1);
        used_owners[row.owner] = true;
        w.u32(row.owner);
        w.string(var_before.name, scalar_variable_text_limit);
        w.owned.add(std::max(var_before.name.size(), std::string{}.capacity()) + 1); // Second owned name after decode.
        w.u8(static_cast<uint8_t>(var_before.type));
        w.u8(row.values.expected_present);
        w.u8(row.values.desired_present);
        for (size_t side = 0; side < 2; ++side) {
            const auto& item = side ? var_after : var_before;
            const bool present = side ? row.values.desired_present : row.values.expected_present;
            require_with_context(std::isfinite(item.floating)
                    && (item.type == ScalarVariableType::integer || item.integer == 0)
                    && (item.type == ScalarVariableType::floating || item.floating == 0)
                    && (item.type == ScalarVariableType::string || item.string.empty()),
                "Invalid inactive workspace variable value");
            require_with_context(present || (item.integer == 0 && item.floating == 0 && item.string.empty()), "Absent workspace variable carries a value");
            variable_bytes += std::max(item.string.size(), std::string{}.capacity()) + 1;
            require_with_context(variable_bytes <= scalar_variable_bytes_limit, "Workspace variable values exceed 1 MiB");
            if (!present) { continue; }
            switch (item.type) {
            case ScalarVariableType::integer:
                w.i32(item.integer);
                break;
            case ScalarVariableType::floating:
                w.f32(item.floating);
                break;
            case ScalarVariableType::string:
                w.string(item.string, scalar_variable_text_limit);
                break;
            }
        }
    }
    require_with_context(value.placements.size() <= inventory_placement_rows_limit
            && value.placement_items.size() <= value.placements.size(),
        "Invalid placement item/row count");
    if (!value.placements.empty()) {
        require_with_context(value.primitives.empty() && value.localized.empty() && value.strrefs.empty()
                && value.strings.empty() && value.spatial.empty() && value.spawns.empty() && value.variables.empty()
                && value.tiles.empty() && value.memberships.empty() && !arrays,
            "Mixed durable placement operations are unsupported");
    }
    w.rows(value.placement_items);
    std::array<std::string, inventory_placement_rows_limit> item_paths;
    std::array<bool, inventory_placement_rows_limit> used_items{};
    for (size_t i = 0; i < value.placement_items.size(); ++i) {
        const auto& item = value.placement_items[i];
        item_paths[i] = detail::workspace_path_key(item.path);
        require_with_context(item.type == ObjectType::item && !item.uuid.is_nil(), "Placement item requires nested Item UUID");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(item_paths[i] != item_paths[j] || item.uuid != value.placement_items[j].uuid,
                "Repeated durable placement item");
        }
        w.string(item.path, 1024);
        w.u8(static_cast<uint8_t>(item.type));
        for (auto byte : item.uuid.as_bytes()) {
            w.u8(std::to_integer<uint8_t>(byte));
        }
    }
    w.rows(value.placements);
    for (size_t i = 0; i < value.placements.size(); ++i) {
        const auto& row = value.placements[i];
        require_with_context(row.owner < value.owners.size(), "Invalid placement owner index");
        const auto& owner = value.owners[row.owner];
        require_with_context((owner.type == ObjectType::creature || owner.type == ObjectType::item || owner.type == ObjectType::placeable)
                && row.expected.valid() && row.desired.valid() && row.expected != row.desired,
            "Invalid placement owner type or position");
        if (row.expected.equipped() || row.desired.equipped()) {
            require_with_context(owner.type == ObjectType::creature, "Equipment placement requires Creature owner");
        }
        if (row.item != UINT32_MAX) {
            require_with_context(row.item < value.placement_items.size()
                    && row.ref_index == UINT32_MAX && row.ref_resref.empty(),
                "Invalid authored placement item index or reference fields");
            const auto& item = value.placement_items[row.item];
            require_with_context(owner.path == item.path && owner.uuid != item.uuid && !used_items[row.item],
                "Invalid or repeated authored placement item");
            used_items[row.item] = true;
        } else {
            require_with_context(owner.uuid.is_nil() && !row.ref_resref.empty()
                    && (row.expected.equipped() ? row.ref_index == UINT32_MAX : row.ref_index < 1024),
                "Invalid standalone blueprint placement reference");
            for (size_t j = 0; j < i; ++j) {
                const auto& prior = value.placements[j];
                if (prior.item != UINT32_MAX || prior.owner != row.owner) { continue; }
                require_with_context(row.expected.equipped()
                        ? (!prior.expected.equipped() || prior.expected.equip_slot != row.expected.equip_slot)
                        : (prior.expected.equipped() || prior.ref_index != row.ref_index),
                    "Repeated standalone blueprint placement source");
            }
        }
        used_owners[row.owner] = true;
        w.u32(row.owner);
        w.u32(row.item);
        w.integer(row.expected.x, 2);
        w.integer(row.expected.y, 2);
        w.u8(row.expected.equip_slot);
        w.integer(row.desired.x, 2);
        w.integer(row.desired.y, 2);
        w.u8(row.desired.equip_slot);
        if (row.item == UINT32_MAX) {
            w.u32(row.ref_index);
            w.string(row.ref_resref.view(), Resref::maximum_size);
        }
    }
    for (size_t i = 0; i < value.placement_items.size(); ++i) {
        require_with_context(used_items[i], "Unused durable placement item");
    }
    require_with_context(value.tile_fields.size() <= area_tile_field_count && value.tile_grids.size() <= area_tile_field_owners_limit
            && value.tiles.size() <= tile_assignment_fields_limit,
        "Durable tile table limits exceeded");
    require_with_context(!value.tiles.empty() || (value.tile_fields.empty() && value.tile_grids.empty()), "Unused durable tile tables");
    if (!value.tiles.empty()) {
        require_with_context(value.primitives.empty() && value.localized.empty() && value.strrefs.empty() && value.strings.empty()
                && value.spatial.empty() && value.spawns.empty() && value.variables.empty() && value.placements.empty() && !arrays,
            "Mixed durable tile operations are unsupported");
    }
    std::array<bool, area_tile_field_count> used_fields{}, used_storage{};
    std::array<bool, area_tile_field_owners_limit> used_grids{};
    std::array<bool, smalls::propset_snapshot_objects_limit> grid_owners{};
    w.rows(value.tile_fields);
    for (size_t i = 0; i < value.tile_fields.size(); ++i) {
        const auto& descriptor = value.tile_fields[i];
        const auto& field = descriptor.field;
        require_with_context(!field.schema.empty() && !field.field.empty() && descriptor.storage < AreaTileField::invalid,
            "Invalid durable tile descriptor");
        const auto native = !area_tile_byte_field(descriptor.storage) ? smalls::TileIntegerDomain{} : smalls::TileIntegerDomain{0, UINT8_MAX};
        require_with_context(field.domain.minimum >= native.minimum && field.domain.maximum <= native.maximum
                && field.domain.minimum <= field.domain.maximum,
            "Invalid durable tile domain");
        const auto storage = size_t(descriptor.storage);
        require_with_context(!used_storage[storage], "Duplicate durable native tile destination");
        used_storage[storage] = true;
        for (size_t j = 0; j < i; ++j) {
            require_with_context(field.schema != value.tile_fields[j].field.schema || field.field != value.tile_fields[j].field.field,
                "Duplicate durable tile field name");
        }
        w.string(field.schema, 256);
        w.string(field.field, 256);
        w.u8(uint8_t(descriptor.storage));
        w.i32(field.domain.minimum);
        w.i32(field.domain.maximum);
    }
    w.rows(value.tile_grids);
    for (const auto& grid : value.tile_grids) {
        require_with_context(grid.owner < value.owners.size() && !grid_owners[grid.owner], "Invalid or repeated durable tile grid owner");
        const auto& owner = value.owners[grid.owner];
        require_with_context(owner.type == ObjectType::area && owner.uuid.is_nil() && grid.width > 0 && grid.height > 0
                && uint64_t(grid.width) * uint64_t(grid.height) <= view_cells_limit,
            "Invalid durable Area grid identity");
        grid_owners[grid.owner] = used_owners[grid.owner] = true;
        w.u32(grid.owner);
        w.i32(grid.width);
        w.i32(grid.height);
        w.string(grid.tileset.view());
    }
    w.rows(value.tiles);
    for (size_t i = 0; i < value.tiles.size(); ++i) {
        const auto& row = value.tiles[i];
        require_with_context(row.grid < value.tile_grids.size() && row.field < value.tile_fields.size(), "Invalid durable tile row indices");
        const auto& grid = value.tile_grids[row.grid];
        const auto domain = value.tile_fields[row.field].field.domain;
        require_with_context(row.cell < uint64_t(grid.width) * uint64_t(grid.height)
                && row.expected != row.desired && row.expected >= domain.minimum && row.expected <= domain.maximum
                && row.desired >= domain.minimum && row.desired <= domain.maximum,
            "Invalid durable tile values or cell");
        if (i) {
            const auto& prior = value.tiles[i - 1];
            require_with_context(std::tie(prior.grid, prior.cell, prior.field) < std::tie(row.grid, row.cell, row.field),
                "Durable tile rows must be sorted and unique");
        }
        used_grids[row.grid] = used_fields[row.field] = true;
        w.u32(row.grid);
        w.u32(row.cell);
        w.u32(row.field);
        w.i32(row.expected);
        w.i32(row.desired);
    }
    for (size_t i = 0; i < value.tile_fields.size(); ++i) {
        require_with_context(used_fields[i], "Unused durable tile descriptor");
    }
    for (size_t i = 0; i < value.tile_grids.size(); ++i) {
        require_with_context(used_grids[i], "Unused durable tile grid");
    }
    require_with_context(value.memberships.size() <= workspace_identity_requests_limit,
        "Durable membership root limit exceeded");
    if (!value.memberships.empty()) {
        require_with_context(value.primitives.empty() && value.localized.empty() && value.strrefs.empty()
                && value.strings.empty() && value.spatial.empty() && value.spawns.empty()
                && value.variables.empty() && value.placements.empty() && !arrays,
            "Membership records may only accompany tile operations");
    }
    w.rows(value.memberships);
    for (size_t i = 0; i < value.memberships.size(); ++i) {
        const auto& row = value.memberships[i];
        require_with_context(row.owner < value.owners.size(), "Invalid durable membership owner");
        const auto& owner = value.owners[row.owner];
        const auto collection = static_cast<size_t>(row.collection);
        const bool is_container = collection >= size_t(WorkspaceCollection::inventory)
            && collection <= size_t(WorkspaceCollection::store_weapons);
        if (is_container) {
            require_with_context(value.tiles.empty(), "Container memberships cannot accompany tile operations");
            require_with_context(row.type == ObjectType::item, "Container membership child must be an Item");
            if (row.collection == WorkspaceCollection::inventory) {
                require_with_context(owner.type == ObjectType::creature || owner.type == ObjectType::item
                        || owner.type == ObjectType::placeable,
                    "Inventory membership requires a Creature, Item or Placeable owner");
                require_with_context(row.equip_slot == inventory_slot_grid && !row.infinite && row.index < workspace_binding_limit,
                    "Invalid inventory membership coordinates or slot");
            } else if (row.collection == WorkspaceCollection::equipment) {
                require_with_context(owner.type == ObjectType::creature, "Equipment membership requires a Creature owner");
                require_with_context(row.equip_slot < 18 && row.x == 0 && row.y == 0 && !row.infinite && row.index == row.equip_slot,
                    "Invalid equipment membership slot or coordinates");
            } else {
                require_with_context(owner.type == ObjectType::store, "Store membership requires a Store owner");
                require_with_context(row.equip_slot == inventory_slot_grid && row.index < workspace_binding_limit,
                    "Invalid store membership slot or index");
            }
            const bool blueprint_ref = row.uuid.is_nil();
            if (blueprint_ref) {
                require_with_context(row.archive.empty() && !row.ref_resref.empty() && owner.uuid.is_nil(),
                    "Standalone blueprint container membership requires canonical ResRef and empty archive");
            } else {
                require_with_context(!row.archive.empty() && row.archive.size() <= workspace_operation_limit && row.ref_resref.empty(),
                    "Instance container membership requires non-empty archive and empty ref_resref");
            }
        } else {
            require_with_context(!row.uuid.is_nil() && !row.archive.empty() && row.archive.size() <= workspace_operation_limit
                    && row.x == 0 && row.y == 0 && row.equip_slot == inventory_slot_grid && !row.infinite && row.ref_resref.empty(),
                "Invalid durable membership UUID, archive or container fields");
            require_with_context(owner.type == ObjectType::area && owner.uuid.is_nil(),
                "Membership parent must be an Area document root");
            constexpr std::array types{ObjectType::creature, ObjectType::door, ObjectType::encounter,
                ObjectType::item, ObjectType::placeable, ObjectType::sound, ObjectType::store,
                ObjectType::trigger, ObjectType::waypoint};
            require_with_context(collection >= size_t(WorkspaceCollection::creatures)
                    && collection <= size_t(WorkspaceCollection::waypoints)
                    && row.type == types[collection - size_t(WorkspaceCollection::creatures)]
                    && row.index < workspace_binding_limit,
                "Invalid durable membership collection/type/index");
        }
        if (i) {
            const auto& prior = value.memberships[i - 1];
            const bool prior_container = static_cast<size_t>(prior.collection) >= size_t(WorkspaceCollection::inventory);
            require_with_context(prior_container == is_container, "Cannot mix Area and container memberships");
            require_with_context(std::tie(prior.owner, prior.collection, prior.index) < std::tie(row.owner, row.collection, row.index),
                "Durable membership rows must be sorted and unique");
        }
        if (!row.uuid.is_nil()) {
            for (size_t j = 0; j < i; ++j) {
                const auto& prior = value.memberships[j];
                require_with_context(value.owners[prior.owner].path != owner.path || prior.uuid != row.uuid,
                    "Repeated durable membership UUID");
            }
        }
        used_owners[row.owner] = true;
        w.u32(row.owner);
        for (auto byte : row.uuid.as_bytes()) {
            w.u8(std::to_integer<uint8_t>(byte));
        }
        w.u8(static_cast<uint8_t>(row.type));
        w.u8(static_cast<uint8_t>(row.collection));
        w.u8(row.before_attached);
        w.u32(row.index);
        w.string(row.archive, workspace_operation_limit);
        if (is_container) {
            w.integer(row.x, 2);
            w.integer(row.y, 2);
            w.u8(row.equip_slot);
            w.boolean(row.infinite);
            w.string(row.ref_resref.view(), Resref::maximum_size);
        }
    }
    require_with_context(value.arrays.size() <= smalls::propset_snapshot_fields_limit - value.primitives.size(),
        "Workspace operations exceed 128 combined primitive groups");
    const auto& array_before = value.array_before;
    const auto& array_after = value.array_after;
    size_t array_elements = 0;
    for (const auto* side : {&array_before, &array_after}) {
        for (auto count : {side->integers.size(), side->reals.size(), side->booleans.size(), side->resources.size()}) {
            require_with_context(count <= propset_assignment_elements_limit - array_elements, "Workspace arrays exceed 16384 combined values");
            array_elements += count;
        }
    }
    require_with_context(arrays ? value.elements.size() <= (propset_assignment_elements_limit - array_elements) / 2 : array_elements == 0,
        "Unused array columns or combined workspace value budget exceeded");
    std::array<size_t, 4> before_used{}, after_used{};
    w.rows(value.arrays);
    for (size_t i = 0; i < value.arrays.size(); ++i) {
        const auto& row = value.arrays[i];
        ERRARE("[server/operation-wire] array={} owner={} field={} before={} after={}", i, row.owner, row.field, row.before_count, row.after_count);
        require_with_context(row.owner < value.owners.size() && row.field < value.primitive_fields.size(), "Invalid durable array table index");
        const auto& descriptor = value.primitive_fields[row.field];
        require_with_context(descriptor.field.shape == smalls::PropsetFieldShape::dynamic_array
                && operation_owner_type(value.owners[row.owner].type, descriptor.object_type)
                && row.before_count <= descriptor.field.total_limit && row.after_count <= descriptor.field.total_limit,
            "Durable array shape, owner or length differs from its declaration");
        for (size_t j = 0; j < i; ++j) {
            require_with_context(row.owner != value.arrays[j].owner || row.field != value.arrays[j].field, "Repeated durable array field");
        }
        const auto column = static_cast<size_t>(descriptor.field.primitive);
        const auto compare = [&]<typename T>(const std::vector<T>& a, const std::vector<T>& b) {
            require_with_context(before_used[column] <= a.size() && row.before_count <= a.size() - before_used[column]
                    && after_used[column] <= b.size() && row.after_count <= b.size() - after_used[column],
                "Durable array columns are shorter than their rows");
            const auto before_values = std::span{a}.subspan(before_used[column], row.before_count);
            const auto after_values = std::span{b}.subspan(after_used[column], row.after_count);
            if constexpr (std::is_same_v<T, std::string>) {
                require_with_context(!std::ranges::equal(before_values, after_values), "Unchanged durable array row");
            } else {
                require_with_context(!std::ranges::equal(std::as_bytes(before_values), std::as_bytes(after_values)), "Unchanged durable array row");
            }
        };
        switch (descriptor.field.primitive) {
        case smalls::PropsetPrimitive::integer:
            compare(array_before.integers, array_after.integers);
            break;
        case smalls::PropsetPrimitive::real:
            compare(array_before.reals, array_after.reals);
            break;
        case smalls::PropsetPrimitive::boolean:
            compare(array_before.booleans, array_after.booleans);
            break;
        case smalls::PropsetPrimitive::resref:
            compare(array_before.resources, array_after.resources);
            break;
        }
        before_used[column] += row.before_count;
        after_used[column] += row.after_count;
        used_owners[row.owner] = used_primitives[row.field] = true;
        w.u32(row.owner);
        w.u32(row.field);
        w.u32(row.before_count);
        w.u32(row.after_count);
    }
    require_with_context(before_used == std::array{array_before.integers.size(), array_before.reals.size(), array_before.booleans.size(), array_before.resources.size()}
            && after_used == std::array{array_after.integers.size(), array_after.reals.size(), array_after.booleans.size(), array_after.resources.size()},
        "Unused durable array values");
    write(w, array_before);
    write(w, array_after);
    Budget array_budget{value.arrays.size() * sizeof(WorkspaceArrayGroup), smalls::propset_snapshot_bytes_limit};
    for (const auto* side : {&array_before, &array_after}) {
        array_budget.add(side->integers.size(), sizeof(int32_t));
        array_budget.add(side->reals.size(), sizeof(float));
        array_budget.add(side->booleans.size(), sizeof(uint8_t));
        array_budget.add(side->resources.size(), sizeof(std::string));
        w.rows(side->resources);
        for (const auto& text : side->resources) {
            array_budget.add(std::max(text.size(), std::string{}.capacity()) + 1);
            require_with_context(std::ranges::none_of(text, [](unsigned char c) { return ::tolower(c) != c; }),
                "Noncanonical durable array resource reference");
            w.string(text);
        }
    }
    {
        size_t dep_indices = 0;
        std::array<size_t, 3> columns{};
        w.rows(dependencies.fields);
        for (size_t i = 0; i < dependencies.fields.size(); ++i) {
            const auto& row = dependencies.fields[i];
            ERRARE("[server/operation-wire] dependency={} owner={} field={} count={}", i, row.owner, row.field, row.count);
            require_with_context(row.owner < value.owners.size() && row.field < value.primitive_fields.size(),
                "Invalid dependency owner/descriptor index");
            const auto& descriptor = value.primitive_fields[row.field];
            require_with_context(descriptor.field.shape != smalls::PropsetFieldShape::dynamic_array
                    && descriptor.field.primitive != smalls::PropsetPrimitive::resref
                    && operation_owner_type(value.owners[row.owner].type, descriptor.object_type),
                "Invalid dependency shape/owner type");
            require_with_context(row.count && row.count <= dependencies.elements.size() - dep_indices,
                "Invalid dependency element count");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(row.owner != dependencies.fields[j].owner || row.field != dependencies.fields[j].field,
                    "Repeated dependency field");
            }
            for (const auto& written : value.primitives) {
                require_with_context(row.owner != written.owner || row.field != written.field,
                    "Dependency overlaps a written field");
            }
            for (size_t j = 0; j < row.count; ++j) {
                const auto element = dependencies.elements[dep_indices + j];
                require_with_context(element < descriptor.field.extent && (!j || dependencies.elements[dep_indices + j - 1] < element),
                    "Dependency indices must be ascending unique and within extent");
            }
            dep_indices += row.count;
            columns[static_cast<size_t>(descriptor.field.primitive)] += row.count;
            used_owners[row.owner] = used_primitives[row.field] = true;
            w.u32(row.owner);
            w.u32(row.field);
            w.u32(row.count);
        }
        require_with_context(dep_indices == dependencies.elements.size()
                && columns == std::array{dependencies.expected.integers.size(), dependencies.expected.reals.size(), dependencies.expected.booleans.size()},
            "Dependency columns do not match selected elements");
        w.rows(dependencies.elements);
        for (auto element : dependencies.elements) {
            w.u32(element);
        }
        write(w, dependencies.expected);
    }
    if (records) {
        write_workspace_records(w, value, used_owners, value.elements.size() * 2 + array_elements);
    } else {
        w.u32(0);
        w.u32(0);
    }
    const auto all_used = [](const auto& flags, size_t count) { return std::all_of(flags.begin(), flags.begin() + count, [](bool used) { return used; }); };
    require_with_context(all_used(used_owners, value.owners.size()) && all_used(used_primitives, value.primitive_fields.size())
            && all_used(used_texts, value.text_fields.size()),
        "Unused workspace operation owner/descriptor");
}

void read(Reader& r, WorkspaceObjectOperations& value)
{
    require_with_context(r.u32() == 0x504f4e52, "Invalid workspace operation magic");
    require_with_context(r.integer(2) == 1 && r.integer(2) == 0,
        "Unsupported workspace operation header/version/flags");
    r.string(value.profile, 256);
    r.rows(value.owners, smalls::propset_snapshot_objects_limit, 21, [&](auto& owner) {
        r.string(owner.path, 1024);
        owner.type = static_cast<ObjectType>(r.u8());
        std::array<uint8_t, 16> uuid;
        for (auto& byte : uuid) {
            byte = r.u8();
        }
        owner.uuid = uuids::uuid{uuid};
    });
    r.rows(value.primitive_fields, smalls::propset_snapshot_fields_limit, 23, [&](auto& field) {
        r.string(field.schema, 256);
        field.object_type = static_cast<ObjectType>(r.u8());
        read(r, field.field);
    });
    r.rows(value.text_fields, object_locstring_batch_limit, 14, [&](auto& field) {
        r.string(field.declaration.name, 256);
        field.declaration.storage = static_cast<ObjectTextStorage>(r.u8());
        field.object_type = static_cast<ObjectType>(r.u8());
        r.string(field.declaration.schema, 256);
        r.string(field.declaration.field, 256);
    });
    r.rows(value.primitives, smalls::propset_snapshot_fields_limit, 12, [&](auto& group) {
        group = {r.u32(), r.u32(), r.u32()};
    });
    r.rows(value.elements, propset_assignment_elements_limit, 4, [&](auto& element) { element = r.u32(); });
    read(r, value.before);
    read(r, value.after);
    r.rows(value.localized, object_locstring_batch_limit, 22, [&](auto& row) {
        row.owner = r.u32();
        row.field = r.u32();
        row.translation = r.u32();
        row.expected_present = r.boolean();
        row.desired_present = r.boolean();
        r.string(row.expected, object_locstring_text_limit);
        r.string(row.desired, object_locstring_text_limit);
    });
    r.rows(value.strrefs, object_locstring_batch_limit - value.localized.size(), 16, [&](auto& row) {
        row = {r.u32(), r.u32(), r.u32(), r.u32()};
    });
    r.rows(value.strings, object_locstring_batch_limit - value.localized.size() - value.strrefs.size(), 16, [&](auto& row) {
        row.owner = r.u32();
        row.field = r.u32();
        r.string(row.expected, object_locstring_text_limit);
        r.string(row.desired, object_locstring_text_limit);
    });
    r.rows(value.spatial, object_spatial_slots_limit, 29, [&](auto& row) {
        row.owner = r.u32();
        row.field = static_cast<ObjectSpatialField>(r.u8());
        row.expected = r.vector();
        row.desired = r.vector();
    });
    r.rows(value.spawns, object_spawn_owners_limit, 12, [&](auto& row) {
        row.owner = r.u32();
        for (auto* side : {&row.expected, &row.desired}) {
            r.rows(*side, object_spawn_points_limit, 16, [&](auto& point) {
                point.position = r.vector();
                point.orientation = r.f32();
            });
        }
    });
    r.rows(value.variables, scalar_variable_page_limit, 11, [&](auto& row) {
        row.owner = r.u32();
        auto& before = row.values.expected;
        auto& after = row.values.desired;
        r.string(before.name, scalar_variable_text_limit);
        before.type = static_cast<ScalarVariableType>(r.u8());
        require_with_context(before.type >= ScalarVariableType::integer && before.type <= ScalarVariableType::string, "Invalid workspace variable type");
        r.budget.add(std::max(before.name.size(), std::string{}.capacity()) + 1);
        after.name = before.name;
        after.type = before.type;
        row.values.expected_present = r.boolean();
        row.values.desired_present = r.boolean();
        for (size_t side = 0; side < 2; ++side) {
            auto& item = side ? after : before;
            if (!(side ? row.values.desired_present : row.values.expected_present)) { continue; }
            switch (item.type) {
            case ScalarVariableType::integer:
                item.integer = r.i32();
                break;
            case ScalarVariableType::floating:
                item.floating = r.f32();
                break;
            case ScalarVariableType::string:
                r.string(item.string, scalar_variable_text_limit);
                break;
            }
        }
    });
    r.rows(value.placement_items, inventory_placement_rows_limit, 21, [&](auto& item) {
        r.string(item.path, 1024);
        item.type = static_cast<ObjectType>(r.u8());
        std::array<uint8_t, 16> uuid;
        for (auto& byte : uuid) {
            byte = r.u8();
        }
        item.uuid = uuids::uuid{uuid};
    });
    r.rows(value.placements, inventory_placement_rows_limit, 18, [&](auto& row) {
        row.owner = r.u32();
        row.item = r.u32();
        row.expected = {static_cast<uint16_t>(r.integer(2)), static_cast<uint16_t>(r.integer(2)), r.u8()};
        row.desired = {static_cast<uint16_t>(r.integer(2)), static_cast<uint16_t>(r.integer(2)), r.u8()};
        if (row.item == UINT32_MAX) {
            row.ref_index = r.u32();
            std::string ref;
            r.string(ref, Resref::maximum_size);
            row.ref_resref = Resref{ref};
            require_with_context(!ref.empty() && row.ref_resref.view() == ref, "Noncanonical blueprint placement resref");
        }
    });
    r.rows(value.tile_fields, area_tile_field_count, 17, [&](auto& descriptor) {
        r.string(descriptor.field.schema, 256);
        r.string(descriptor.field.field, 256);
        descriptor.storage = static_cast<AreaTileField>(r.u8());
        descriptor.field.domain = {r.i32(), r.i32()};
    });
    r.rows(value.tile_grids, area_tile_field_owners_limit, 16, [&](auto& grid) {
        grid.owner = r.u32();
        grid.width = r.i32();
        grid.height = r.i32();
        std::string tileset;
        r.string(tileset, Resref::maximum_size);
        grid.tileset = Resref{tileset};
        require_with_context(grid.tileset.view() == tileset, "Noncanonical durable tileset resref");
    });
    r.rows(value.tiles, tile_assignment_fields_limit, 20, [&](auto& row) {
        row = {r.u32(), r.u32(), r.u32(), r.i32(), r.i32()};
    });
    r.rows(value.memberships, workspace_identity_requests_limit, 31, [&](auto& row) {
        row.owner = r.u32();
        std::array<uint8_t, 16> uuid;
        for (auto& byte : uuid) {
            byte = r.u8();
        }
        row.uuid = uuids::uuid{uuid};
        row.type = static_cast<ObjectType>(r.u8());
        row.collection = static_cast<WorkspaceCollection>(r.u8());
        row.before_attached = r.boolean();
        row.index = r.u32();
        r.string(row.archive, workspace_operation_limit);
        if (row.collection >= WorkspaceCollection::inventory && row.collection <= WorkspaceCollection::store_weapons) {
            row.x = static_cast<uint16_t>(r.integer(2));
            row.y = static_cast<uint16_t>(r.integer(2));
            row.equip_slot = r.u8();
            row.infinite = r.boolean();
            std::string ref;
            r.string(ref, Resref::maximum_size);
            row.ref_resref = Resref{ref};
            require_with_context(row.ref_resref.view() == ref, "Noncanonical container membership resref");
        }
    });
    r.rows(value.arrays, smalls::propset_snapshot_fields_limit, 16, [&](auto& row) {
        row = {r.u32(), r.u32(), r.u32(), r.u32()};
    });
    read(r, value.array_before);
    read(r, value.array_after);
    if (!value.arrays.empty()) {
        Reader resource_reader{r.bytes, r.offset, {value.arrays.size() * sizeof(WorkspaceArrayGroup), smalls::propset_snapshot_bytes_limit, &r.budget}};
        size_t elements = value.elements.size() * 2;
        for (const auto* side : {&value.array_before, &value.array_after}) {
            const size_t bytes = side->integers.size() * sizeof(int32_t) + side->reals.size() * sizeof(float) + side->booleans.size();
            require_with_context(bytes <= resource_reader.budget.limit - resource_reader.budget.used, "Array values exceed 1 MiB");
            resource_reader.budget.used += bytes;
            elements += side->integers.size() + side->reals.size() + side->booleans.size();
        }
        require_with_context(elements <= propset_assignment_elements_limit, "Array values exceed 16384 elements");
        for (auto* side : {&value.array_before, &value.array_after}) {
            resource_reader.rows(side->resources, propset_assignment_elements_limit - elements, 4,
                [&](auto& text) { resource_reader.string(text); });
            elements += side->resources.size();
        }
        r.offset = resource_reader.offset;
    } else {
        require_with_context(r.u32() == 0 && r.u32() == 0, "Unused durable array resource columns");
    }
    {
        auto& dependencies = value.dependencies;
        r.rows(dependencies.fields, smalls::propset_snapshot_fields_limit, 12, [&](auto& row) {
            row = {r.u32(), r.u32(), r.u32()};
        });
        r.rows(dependencies.elements, propset_assignment_elements_limit, 4, [&](auto& element) { element = r.u32(); });
        read(r, dependencies.expected);
    }
    read_workspace_records(r, value);
    Writer check{{}, {0, workspace_operation_limit}, {0, workspace_operation_limit}, true};
    check.owned.add(sizeof(value));
    write(check, value);
}
} // namespace view_wire

} // namespace nw::server

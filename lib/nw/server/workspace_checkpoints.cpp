#include "workspace_checkpoints.hpp"

#include "../kernel/Config.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/Creature.hpp"
#include "../objects/Item.hpp"
#include "../objects/ObjectManager.hpp"
#include "../smalls/propset_json.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "../util/scope_exit.hpp"
#include "catalog_views.hpp"
#include "workspace_files.hpp"
#include "workspace_memberships.hpp"

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace nw::server {
namespace {
using Json = nlohmann::json;
constexpr size_t measure_limit = size_t{2} * 1024 * 1024 * 1024;

detail::WorkspaceJsonMetrics measure(const Json& value, uint32_t depth)
{
    const detail::WorkspaceJsonMeasure request{&value, depth};
    detail::WorkspaceJsonMetrics result;
    std::string error;
    const bool measured = detail::measure_workspace_json({&request, 1}, {&result, 1}, error, measure_limit);
    require_with_context(measured, error);
    return result;
}

void collect_depths(Json& value, uint32_t depth, std::span<Json* const> nodes,
    std::span<const uint32_t> order, std::span<uint32_t> depths)
{
    if (value.is_object()) {
        const auto found = std::ranges::lower_bound(order, &value, std::less<Json*>{}, [&](uint32_t n) { return nodes[n]; });
        if (found != order.end() && nodes[*found] == &value) { depths[*found] = depth; }
    }
    if (value.is_structured()) {
        for (auto& child : value) {
            collect_depths(child, depth + 1, nodes, order, depths);
        }
    }
}

size_t json_events(const Json& value)
{
    if (value.is_primitive()) { return 1; }
    size_t result = 2;
    for (const auto& child : value) {
        result += json_events(child) + (value.is_object() ? 1 : 0);
    }
    return result;
}

void charge_events(size_t& events, size_t added, size_t removed = 0)
{
    require_with_context(removed <= events && added <= catalog_area_json_events_limit - (events - removed),
        "Workspace checkpoint JSON structural budget exceeded");
    events = events - removed + added;
}

void replace(Json& destination, Json value, size_t& events)
{
    charge_events(events, json_events(value), json_events(destination));
    destination = std::move(value);
}

// Column buffers are contiguous by primitive kind; rows within each column are
// row-major. This is checkpoint materialization, not a profile interpretation.
template <typename Values>
Json record_rows(std::span<const smalls::RecordColumn> columns, const Values& values)
{
    auto result = Json::array();
    result.get_ref<Json::array_t&>().resize(values.count, Json::object());
    std::array<size_t, 4> offsets{};
    for (const auto& column : columns) {
        const size_t kind = column.type == smalls::DataValueType::integer ? 0
            : column.type == smalls::DataValueType::floating              ? 1
            : column.type == smalls::DataValueType::boolean               ? 2
                                                                          : 3;
        auto& offset = offsets[kind];
        for (auto& row : result) {
            auto value = Json::array();
            for (uint32_t i = 0; i < column.extent; ++i, ++offset) {
                switch (column.type) {
                case smalls::DataValueType::integer:
                    value.push_back(values.integers.at(offset));
                    break;
                case smalls::DataValueType::floating:
                    value.push_back(values.reals.at(offset));
                    break;
                case smalls::DataValueType::boolean:
                    value.push_back(bool(values.booleans.at(offset)));
                    break;
                case smalls::DataValueType::resref:
                case smalls::DataValueType::string:
                    value.push_back(values.strings.at(offset));
                    break;
                default:
                    require_with_context(false, "Unsupported checkpoint record column");
                }
            }
            row[column.name] = column.fixed_array ? std::move(value) : std::move(value.front());
        }
    }
    return result;
}

ObjectBase& native(ObjectManager& objects, ObjectHandle handle)
{
    auto* object = objects.get_object_base(handle);
    require_with_context(object && object->handle() == handle, "Stale workspace checkpoint object");
    return *object;
}

uint64_t runtime_generation(smalls::Runtime& runtime)
{
    const auto generation = runtime.propset_generation();
    require_with_context(generation, "Workspace checkpoint Runtime has no propset pools");
    return generation;
}

struct PrimitiveField {
    smalls::TypeID schema{}, element{};
    const smalls::StructDef* definition = nullptr;
    uint32_t offset = 0, stride = 0;
    smalls::PropsetNativeStorage native_storage = smalls::PropsetNativeStorage::propset;
    uint32_t native_field = 0;
};

PrimitiveField primitive_field(smalls::Runtime& runtime, const WorkspacePrimitiveDescriptor& descriptor)
{
    smalls::PropsetFieldRequest native_request;
    if (smalls::resolve_native_propset_field(descriptor.schema, descriptor.field.name, native_request)) {
        const auto expected_type = native_request.native_storage == smalls::PropsetNativeStorage::area_fields
            ? ObjectType::area
            : native_request.native_storage == smalls::PropsetNativeStorage::module_fields ? ObjectType::module
                                                                                           : ObjectType::item;
        require_with_context(descriptor.object_type == expected_type, "Workspace checkpoint native schema owner type mismatch");
        smalls::PropsetFieldBindings bindings;
        std::string error;
        const bool described = runtime.describe_propset_fields({&native_request, 1}, bindings, error);
        require_with_context(described, error);
        const auto& actual = bindings.fields().front();
        require_with_context(actual.primitive == descriptor.field.primitive && actual.shape == descriptor.field.shape
                && actual.extent == descriptor.field.extent,
            "Workspace checkpoint native layout changed");
        return {smalls::invalid_type_id, actual.element_type, nullptr, 0, 0, native_request.native_storage, native_request.field};
    }
    const auto schema = runtime.type_id(descriptor.schema, false);
    const auto* definition = runtime.get_struct_def(schema);
    require_with_context(definition && definition->is_propset && !definition->is_transient
            && definition->propset_object_type == descriptor.object_type,
        "Workspace checkpoint primitive schema changed");
    const auto field = definition->field_index(descriptor.field.name);
    require_with_context(field < definition->field_count, "Workspace checkpoint primitive field is missing");
    const smalls::PropsetFieldRequest request{schema, field};
    smalls::PropsetFieldBindings bindings;
    std::string error;
    const bool described = runtime.describe_propset_fields({&request, 1}, bindings, error);
    require_with_context(described, error);
    const auto& actual = bindings.fields().front();
    require_with_context(actual.primitive == descriptor.field.primitive && actual.shape == descriptor.field.shape
            && actual.extent == descriptor.field.extent,
        "Workspace checkpoint primitive layout changed");
    const auto* storage = runtime.get_type(actual.storage_type);
    const auto offset = definition->fields[field].offset;
    require_with_context(storage && storage->size && offset <= definition->size
            && actual.extent <= (definition->size - offset) / storage->size,
        "Workspace checkpoint primitive layout exceeds native storage");
    return {schema, actual.element_type, definition, offset, storage->size};
}

Json native_primitive_value(ObjectHandle owner, const PrimitiveField& field, uint32_t index)
{
    if (field.native_storage == smalls::PropsetNativeStorage::item_visuals) {
        const auto* visuals = kernel::objects().components().find_item_visuals(owner);
        require_with_context(visuals != nullptr, "Workspace checkpoint item visual component is absent");
        if (field.native_field == static_cast<uint32_t>(ObjectItemVisualField::model_color)) {
            require_with_context(index < ObjectItemVisualState::model_color_count, "Workspace checkpoint model color index out of range");
            return static_cast<int32_t>(visuals->model_colors[index]);
        }
        if (field.native_field == static_cast<uint32_t>(ObjectItemVisualField::model_part)) {
            require_with_context(index < ObjectItemVisualState::model_part_count, "Workspace checkpoint model part index out of range");
            return static_cast<int32_t>(visuals->model_parts[index]);
        }
        require_with_context(index < ObjectItemVisualState::part_color_count, "Workspace checkpoint part color index out of range");
        return static_cast<int32_t>(visuals->part_colors[index]);
    }
    const auto kind = field.native_storage == smalls::PropsetNativeStorage::area_fields
        ? ObjectNativeFieldKind::area
        : ObjectNativeFieldKind::module;
    const ObjectAreaModuleTarget target{owner, kind, static_cast<uint8_t>(field.native_field), static_cast<uint8_t>(index)};
    ObjectAreaModuleAssignment captured{};
    std::string error;
    const bool ok = capture_object_area_module_fields({&target, 1}, {&captured, 1}, error);
    require_with_context(ok, error);
    return captured.expected.is_real ? Json(captured.expected.real) : Json(captured.expected.integer);
}

Json primitive_value(smalls::Runtime& runtime, smalls::JsonSerializer& serializer,
    const smalls::Value& ref, const PrimitiveField& field, uint32_t index)
{
    const auto value = runtime.read_value_field_at_offset(ref, field.offset + index * field.stride, field.element);
    require_with_context(value.type_id != smalls::invalid_type_id, "Workspace checkpoint primitive read failed");
    auto result = serializer.serialize_value(value, field.element);
    require_with_context(result.is_number_integer() || result.is_boolean() || (result.is_number_float() && std::isfinite(result.get<double>())),
        "Workspace checkpoint primitive is not a finite supported value");
    return result;
}

int32_t tile_integer(const Json& value)
{
    if (value.is_number_unsigned()) {
        const auto integer = value.get<uint64_t>();
        require_with_context(integer <= INT32_MAX, "CAF tile integer exceeds int32 storage");
        return int32_t(integer);
    }
    require_with_context(value.is_number_integer(), "CAF tile value is not an integer");
    const auto integer = value.get<int64_t>();
    require_with_context(integer >= INT32_MIN && integer <= INT32_MAX, "CAF tile integer exceeds int32 storage");
    return int32_t(integer);
}

void check_value(const Json& value, smalls::PropsetPrimitive primitive, const PropsetAssignmentValues& expected, size_t offset)
{
    if (primitive == smalls::PropsetPrimitive::integer) {
        require_with_context(tile_integer(value) == expected.integers[offset], "Workspace checkpoint integer differs from operation expectation");
    } else if (primitive == smalls::PropsetPrimitive::real) {
        require_with_context(value.is_number_float() && std::bit_cast<uint32_t>(value.get<float>()) == std::bit_cast<uint32_t>(expected.reals[offset]),
            "Workspace checkpoint float differs from operation expectation");
    } else if (primitive == smalls::PropsetPrimitive::resref) {
        require_with_context(value.is_string() && value.get_ref<const std::string&>() == expected.resources[offset],
            "Workspace checkpoint reference differs from operation expectation");
    } else {
        require_with_context(value.is_boolean() && value.get<bool>() == bool(expected.booleans[offset]), "Workspace checkpoint boolean differs from operation expectation");
    }
}

Json desired_value(smalls::PropsetPrimitive primitive, const PropsetAssignmentValues& desired, size_t offset)
{
    switch (primitive) {
    case smalls::PropsetPrimitive::integer:
        return desired.integers[offset];
    case smalls::PropsetPrimitive::real:
        return desired.reals[offset];
    case smalls::PropsetPrimitive::boolean:
        return bool(desired.booleans[offset]);
    case smalls::PropsetPrimitive::resref:
        return desired.resources[offset];
    }
    throw std::runtime_error(error_with_context("Unsupported workspace checkpoint primitive"));
}

ObjectLocStringTarget text_target(smalls::Runtime& runtime, ObjectHandle owner, const WorkspaceTextDescriptor& descriptor)
{
    ObjectLocStringTarget result{owner, descriptor.declaration.storage};
    if (result.storage == ObjectTextStorage::propset_text_ref) {
        result.propset_type = runtime.type_id(descriptor.declaration.schema, false);
        const auto* definition = runtime.get_struct_def(result.propset_type);
        require_with_context(definition && definition->is_propset && !definition->is_transient
                && definition->propset_object_type == descriptor.object_type,
            "Workspace checkpoint text schema changed");
        result.field_index = definition->field_index(descriptor.declaration.field);
        require_with_context(result.field_index < definition->field_count, "Workspace checkpoint text field is missing");
    }
    return result;
}

// Native CAF storage keys, matching AreaTile::to_json; these are not profile
// field names or editing policy.
constexpr std::array<std::string_view, area_tile_field_count> tile_members{
    "id", "height", "orientation", "animloop1", "animloop2", "animloop3",
    "mainlight1", "mainlight2", "srclight1", "srclight2", "liquid"};
static_assert(tile_members.size() == size_t(AreaTileField::invalid));

struct TextDestination {
    Json* parent = nullptr;
    std::string_view name;
    uint32_t depth = 0;
};

ObjectStringTarget plain_string_target(smalls::Runtime& runtime, ObjectHandle owner, const WorkspaceTextDescriptor& descriptor)
{
    ObjectStringTarget result{owner, ObjectStringSlot::comment};
    switch (descriptor.declaration.storage) {
    case ObjectTextStorage::object_tag:
        result.slot = ObjectStringSlot::tag;
        break;
    case ObjectTextStorage::object_comment:
        result.slot = ObjectStringSlot::comment;
        break;
    case ObjectTextStorage::propset_string:
    case ObjectTextStorage::propset_resref: {
        result.slot = descriptor.declaration.storage == ObjectTextStorage::propset_string
            ? ObjectStringSlot::propset_string
            : ObjectStringSlot::propset_resref;
        result.propset_type = runtime.type_id(descriptor.declaration.schema, false);
        const auto* definition = runtime.get_struct_def(result.propset_type);
        require_with_context(definition && definition->is_propset && !definition->is_transient
                && definition->propset_object_type == descriptor.object_type,
            "Workspace checkpoint plain text schema changed");
        result.field_index = definition->field_index(descriptor.declaration.field);
        require_with_context(result.field_index < definition->field_count, "Workspace checkpoint plain text field is missing");
        break;
    }
    case ObjectTextStorage::area_script:
    case ObjectTextStorage::module_string:
    case ObjectTextStorage::module_resref:
    case ObjectTextStorage::module_script: {
        result.slot = descriptor.declaration.storage == ObjectTextStorage::area_script
            ? ObjectStringSlot::area_script
            : descriptor.declaration.storage == ObjectTextStorage::module_string ? ObjectStringSlot::module_string
            : descriptor.declaration.storage == ObjectTextStorage::module_resref ? ObjectStringSlot::module_resref
                                                                                 : ObjectStringSlot::module_script;
        require_with_context(resolve_native_string_field(descriptor.declaration.storage, descriptor.declaration.field, result.field_index),
            "Workspace checkpoint native plain text field is unknown");
        break;
    }
    default:
        require_with_context(false, "Unsupported workspace checkpoint plain text storage");
    }
    return result;
}

TextDestination text_destination(Json& object, uint32_t depth, ObjectType owner_type, const WorkspaceTextDescriptor& field)
{
    switch (field.declaration.storage) {
    case ObjectTextStorage::object_name:
        return {&object.at("object"), "name", depth + 2};
    case ObjectTextStorage::object_tag:
        if (owner_type == ObjectType::module) {
            return {&object, "tag", depth + 1};
        }
        return {&object.at("object"), "tag", depth + 2};
    case ObjectTextStorage::object_comment:
        require_with_context(owner_type != ObjectType::module, "Module checkpoints do not store an authored comment");
        return {&object.at("object"), "comment", depth + 2};
    case ObjectTextStorage::area_name:
    case ObjectTextStorage::module_name:
        return {&object, "name", depth + 1};
    case ObjectTextStorage::module_description:
        return {&object, "description", depth + 1};
    case ObjectTextStorage::propset_text_ref:
    case ObjectTextStorage::propset_string:
    case ObjectTextStorage::propset_resref:
        return {&object.at(field.declaration.schema), field.declaration.field, depth + 2};
    case ObjectTextStorage::area_script:
    case ObjectTextStorage::module_script:
        return {&object.at("scripts"), field.declaration.field, depth + 2};
    case ObjectTextStorage::module_string:
    case ObjectTextStorage::module_resref:
        return {&object, field.declaration.field, depth + 1};
    default:
        require_with_context(false, "Unsupported workspace checkpoint text destination");
    }
    throw std::runtime_error("Unreachable workspace checkpoint destination");
}

void ensure_text(smalls::Runtime& runtime, const ObjectLocStringTarget& target, Json& destination, size_t& events)
{
    if (!destination.is_object()) {
        // Missing/null and the existing TextRef string/integer shorthand have no
        // extension keys to preserve. Materialize the complete authored value.
        LocString text;
        std::string error;
        const bool read = read_object_locstrings(runtime, {&target, 1}, {&text, 1}, error);
        require_with_context(read, error);
        require_with_context(text.retained_bytes() <= object_locstring_bytes_limit, "Workspace checkpoint authored text exceeds 1 MiB");
        replace(destination, Json(text), events);
    }
    require_with_context(destination.contains("strref") && destination.at("strref").is_number_integer()
            && destination.contains("strings") && destination.at("strings").is_array(),
        "Malformed workspace checkpoint authored text");
}

} // namespace

struct PreparedWorkspaceCheckpointUpdates::State {
    struct Field {
        Json::object_t* parent = nullptr;
        Json* destination = nullptr;
        std::string name;
        Json replacement;
        Json::object_t::node_type inserted;
        detail::WorkspaceJsonMetrics before;
        uint32_t document = 0, depth = 0;
    };
    struct Document {
        size_t bytes = 0, events = 0;
        bool touched = false;
    };
    struct Structural {
        uint32_t document = 0;
        WorkspaceSnapshotGraph candidate;
        std::vector<uint32_t> depths, live_order;
        WorkspaceDocumentIdentities identity;
        WorkspaceDocumentIdentities* destination = nullptr;
    };
    std::vector<Structural> structural;
    WorkspaceCheckpointSources* owner = nullptr;
    smalls::Runtime* runtime = nullptr;
    kernel::Strings* strings = nullptr;
    uint64_t generation = 0, service_generation = 0, runtime_generation = 0;
    std::string profile;
    std::vector<Field> fields;
    std::vector<Document> metrics;
    std::vector<WorkspaceOperationDocument> documents;
    size_t events = 0;
    bool ready = false;

    size_t field_index(Json& parent, std::string_view name, uint32_t document, uint32_t depth)
    {
        require_with_context(parent.is_object(), "Workspace checkpoint field parent is not an object");
        auto* map = &parent.get_ref<Json::object_t&>();
        const auto prior = std::ranges::find_if(fields, [&](const auto& row) { return row.parent == map && row.name == name; });
        if (prior != fields.end()) { return static_cast<size_t>(prior - fields.begin()); }
        (void)append_field(parent, name, document, depth);
        return fields.size() - 1;
    }

    Json& field(Json& parent, std::string_view name, uint32_t document, uint32_t depth)
    {
        return fields[field_index(parent, name, document, depth)].replacement;
    }

    // Call only for disjoint targets already validated by their batch contract.
    Json& append_field(Json& parent, std::string_view name, uint32_t document, uint32_t depth)
    {
        require_with_context(parent.is_object(), "Workspace checkpoint field parent is not an object");
        auto* map = &parent.get_ref<Json::object_t&>();
        Field row;
        row.parent = map;
        row.name = name;
        row.document = document;
        row.depth = depth;
        const auto found = map->find(name);
        if (found != map->end()) {
            row.destination = &found->second;
            row.before = measure(*row.destination, depth);
            row.replacement = *row.destination;
        } else {
            charge_events(events, 2); // Missing final member: key and null.
        }
        fields.push_back(std::move(row));
        metrics[document].touched = true;
        return fields.back().replacement;
    }
};

PreparedWorkspaceCheckpointUpdates::PreparedWorkspaceCheckpointUpdates() = default;
PreparedWorkspaceCheckpointUpdates::~PreparedWorkspaceCheckpointUpdates() = default;
PreparedWorkspaceCheckpointUpdates::PreparedWorkspaceCheckpointUpdates(PreparedWorkspaceCheckpointUpdates&&) noexcept = default;
PreparedWorkspaceCheckpointUpdates& PreparedWorkspaceCheckpointUpdates::operator=(PreparedWorkspaceCheckpointUpdates&&) noexcept = default;
bool PreparedWorkspaceCheckpointUpdates::ready() const noexcept { return state_ && state_->ready; }
std::span<const WorkspaceOperationDocument> PreparedWorkspaceCheckpointUpdates::documents() const noexcept
{
    return ready() ? std::span<const WorkspaceOperationDocument>{state_->documents} : std::span<const WorkspaceOperationDocument>{};
}

WorkspaceCheckpointSources::WorkspaceCheckpointSources() = default;
WorkspaceCheckpointSources::~WorkspaceCheckpointSources() = default;
WorkspaceCheckpointSources::WorkspaceCheckpointSources(WorkspaceCheckpointSources&& other) noexcept { *this = std::move(other); }
WorkspaceCheckpointSources& WorkspaceCheckpointSources::operator=(WorkspaceCheckpointSources&& other) noexcept
{
    if (this != &other) {
        // Generations belong to receiver addresses, not to moved DOM contents.
        // Exhaustion permanently fences this receiver instead of aliasing a token.
        if (generation_) { ++generation_; }
        if (baseline_generation_) { ++baseline_generation_; }
        documents_ = std::move(other.documents_);
        world_ = other.world_;
        service_generation_ = other.service_generation_;
        runtime_generation_ = other.runtime_generation_;
        events_ = other.events_;
        ready_ = other.ready_ && generation_ && baseline_generation_;
        other.ready_ = false;
        if (other.generation_) { ++other.generation_; }
        if (other.baseline_generation_) { ++other.baseline_generation_; }
    }
    return *this;
}

bool adopt_workspace_checkpoint_sources(WorkspaceCheckpointSources& sources,
    WorkspaceCheckpointSources&& prepared, std::string& error)
{
    ERRARE("[server/checkpoints] adopt existing={} incoming={}", sources.size(), prepared.size());
    error.clear();
    try {
        require_with_context(&sources != &prepared && prepared.ready_ && !prepared.documents_.empty()
                && (sources.ready_ || sources.documents_.empty()),
            "Invalid workspace checkpoint source adoption");
        require_with_context(sources.generation_ && sources.generation_ != UINT64_MAX
                && prepared.generation_ && prepared.generation_ != UINT64_MAX
                && sources.baseline_generation_ && sources.baseline_generation_ != UINT64_MAX
                && prepared.baseline_generation_ && prepared.baseline_generation_ != UINT64_MAX,
            "Workspace checkpoint source generation exhausted");
        require_with_context(prepared.service_generation_ == kernel::services().generation()
                && prepared.runtime_generation_ == runtime_generation(kernel::runtime())
                && (!sources.ready_ || (sources.world_ == prepared.world_ && sources.service_generation_ == prepared.service_generation_ && sources.runtime_generation_ == prepared.runtime_generation_)),
            "Workspace checkpoint adoption world/runtime differs");
        require_with_context(prepared.documents_.size() <= workspace_file_limit - sources.documents_.size(),
            "Workspace checkpoint adoption document limit exceeded");
        std::vector<std::string> paths;
        std::vector<uint64_t> handles;
        size_t bytes = 0, events = 0;
        for (const auto* owner : {&sources, &prepared}) {
            for (const auto& document : owner->documents_) {
                ERRARE("[server/checkpoints] adopt path='{}'", std::string_view{document.path});
                require_with_context(owner != &prepared || !document.touched, "Cannot adopt dirty checkpoint sources");
                const auto reserved = std::max(document.raw_bytes, document.encoded_bytes);
                require_with_context(reserved <= workspace_document_limit && reserved <= workspace_commit_limit - bytes
                        && document.events <= catalog_area_json_events_limit - events
                        && document.graph.nodes.size() <= workspace_binding_limit - handles.size(),
                    "Workspace checkpoint adoption budget exceeded");
                bytes += reserved;
                events += document.events;
                auto key = detail::workspace_path_key(document.path);
                require_with_context(std::ranges::find(paths, key) == paths.end(), "Repeated workspace checkpoint adoption path");
                paths.push_back(std::move(key));
                for (const auto& node : document.graph.nodes) {
                    require_with_context(kernel::objects().valid(node.object), "Stale workspace checkpoint adoption object");
                    handles.push_back(node.object.to_ull());
                }
            }
        }
        std::ranges::sort(handles);
        require_with_context(std::adjacent_find(handles.begin(), handles.end()) == handles.end(),
            "Workspace checkpoint adoption shares native objects");
        // All fallible work precedes the first move. Unique DOM allocations keep
        // their graph-node addresses when the <=16 document headers relocate.
        static_assert(std::is_nothrow_move_constructible_v<WorkspaceCheckpointSources::Document>);
        sources.documents_.reserve(sources.documents_.size() + prepared.documents_.size());
        for (auto& document : prepared.documents_) {
            sources.documents_.push_back(std::move(document));
        }
        sources.world_ = prepared.world_;
        sources.service_generation_ = prepared.service_generation_;
        sources.runtime_generation_ = prepared.runtime_generation_;
        sources.events_ = events;
        sources.ready_ = true;
        ++sources.generation_;
        prepared.documents_.clear();
        prepared.events_ = 0;
        prepared.ready_ = false;
        ++prepared.generation_;
        ++prepared.baseline_generation_;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool discard_workspace_checkpoint_sources(WorkspaceCheckpointSources& sources,
    std::span<const std::string_view> paths, std::string& error)
{
    ERRARE("[server/checkpoints] discard sources={}", paths.size());
    error.clear();
    try {
        require_with_context(sources.ready_ && paths.size() <= workspace_file_limit,
            "Invalid workspace checkpoint discard batch");
        if (paths.empty()) { return true; }
        require_with_context(sources.generation_ && sources.generation_ != UINT64_MAX,
            "Workspace checkpoint source generation exhausted");
        std::array<bool, workspace_file_limit> removed{};
        size_t events = sources.events_;
        for (const auto path : paths) {
            ERRARE("[server/checkpoints] discard path='{}'", path);
            const auto found = std::ranges::find(sources.documents_, path, &WorkspaceCheckpointSources::Document::path);
            require_with_context(found != sources.documents_.end() && !found->touched,
                "Workspace checkpoint discard path is unknown or dirty");
            const auto index = static_cast<size_t>(found - sources.documents_.begin());
            require_with_context(!removed[index], "Repeated workspace checkpoint discard path");
            removed[index] = true;
            events -= found->events;
        }
        for (size_t i = sources.documents_.size(); i-- > 0;) {
            if (removed[i]) { sources.documents_.erase(sources.documents_.begin() + i); }
        }
        sources.events_ = events;
        ++sources.generation_;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_checkpoint_sources(ObjectManager& objects, uint64_t world,
    std::span<const WorkspaceIdentitySource> input, std::span<const WorkspaceDocumentIdentities> identities,
    WorkspaceCheckpointSources& output, std::string& error)
{
    ERRARE("[server/checkpoints] prepare world={} sources={}", world, input.size());
    error.clear();
    try {
        require_with_context(&objects == &kernel::objects() && world && !input.empty() && input.size() <= workspace_file_limit,
            "Invalid workspace checkpoint source batch");
        WorkspaceCheckpointSources staged;
        staged.world_ = world;
        staged.service_generation_ = kernel::services().generation();
        staged.runtime_generation_ = runtime_generation(kernel::runtime());
        std::vector<WorkspaceGraphRoot> roots;
        size_t bytes = 0;
        std::vector<std::string> keys;
        for (const auto& source : input) {
            ERRARE("[server/checkpoints] source path='{}' bytes={}", source.path, source.bytes.size());
            require_with_context(((source.root.object.type == ObjectType::area || source.root.object.type == ObjectType::module)
                                     && source.root.profile == SerializationProfile::instance)
                    || (standalone_view_scope(source.root.object) && source.root.profile == SerializationProfile::blueprint),
                "Workspace checkpoint source requires a native Area/Module or standalone blueprint");
            require_with_context(!source.bytes.empty() && source.bytes.size() <= workspace_document_limit
                    && source.bytes.size() <= workspace_commit_limit - bytes,
                "Workspace checkpoint source byte limit exceeded");
            bytes += source.bytes.size();
            auto key = detail::workspace_path_key(source.path);
            require_with_context(key.ends_with(".json") && std::ranges::find(keys, key) == keys.end()
                    && (source.root.object.type == ObjectType::module     ? key.ends_with(".ifo.json")
                            : source.root.object.type == ObjectType::area ? key.ends_with(".caf.json")
                                                                          : serial_id_to_obj_type(ResourceType::to_string(Resource::from_path(path_from_string(key)).type)) == source.root.object.type),
                "Invalid/repeated workspace checkpoint path");
            keys.push_back(std::move(key));
            roots.push_back(source.root);
        }
        std::vector<WorkspaceGraph> graphs;
        const bool collected = collect_workspace_graphs(objects, world, roots, graphs, error);
        require_with_context(collected, error);
        for (auto& graph : graphs) {
            if (graph.profile == SerializationProfile::blueprint) { graph.nodes.resize(1); }
        }
        staged.documents_.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& source = input[i];
            ERRARE("[server/checkpoints] map source={} path='{}'", i, source.path);
            const auto identity = std::ranges::find(identities, source.path, &WorkspaceDocumentIdentities::path);
            require_with_context(identity != identities.end() && identity->world() == world
                    && identity->service_generation() == staged.service_generation_ && identity->root() == source.root.object
                    && identity->objects().size() + 1 == graphs[i].nodes.size(),
                "Workspace checkpoint identity table differs from source graph");
            WorkspaceCheckpointSources::Document document;
            document.path = source.path;
            document.digest = detail::workspace_digest(source.bytes);
            document.graph = std::move(graphs[i]);
            document.raw_bytes = source.bytes.size();
            const auto previous_events = staged.events_;
            document.source = std::make_unique<Json>(Json::parse(source.bytes, [&](int depth, Json::parse_event_t, Json&) {
                require_with_context(depth <= catalog_area_json_depth_limit && staged.events_ < catalog_area_json_events_limit,
                    "Workspace checkpoint source JSON depth/event limit exceeded");
                ++staged.events_;
                return true;
            }));
            if (source.root.profile == SerializationProfile::instance) {
                if (source.root.object.type == ObjectType::area) {
                    require_with_context(document.source->is_object() && document.source->value("$type", std::string{}) == "CAF"
                            && document.source->contains("$version") && document.source->at("$version") == Area::json_archive_version,
                        "Unsupported workspace checkpoint CAF format");
                }
                const bool mapped = detail::collect_workspace_snapshot_objects(world, document.graph, *document.source, document.nodes, error);
                require_with_context(mapped, error);
            } else {
                require_with_context(document.source->is_object() && document.source->at("object").is_object()
                        && document.source->at("object").at("resref").get_ref<const std::string&>() == document.graph.nodes[0].resref.view(),
                    "Workspace blueprint checkpoint root differs from its source");
                document.nodes.push_back(document.source.get());
            }
            bool normalized = false;
            auto& runtime = kernel::runtime();
            if (runtime.profile_archive_migration_available()) {
                std::vector<uint32_t> addresses(document.nodes.size()), depths(document.nodes.size(), UINT32_MAX);
                std::iota(addresses.begin(), addresses.end(), 0u);
                std::ranges::sort(addresses, std::less<Json*>{}, [&](uint32_t n) { return document.nodes[n]; });
                collect_depths(*document.source, 0, document.nodes, addresses, depths);
                require_with_context(std::ranges::none_of(depths, [](uint32_t depth) { return depth == UINT32_MAX; }),
                    "Workspace migration source node depth is missing");
                std::ranges::sort(addresses, std::greater<uint32_t>{}, [&](uint32_t n) { return depths[n]; });
                // Children precede parents: each parent replacement must include
                // its already-normalized children. Never retain old node pointers
                // after replacing an ancestor; rebuild the graph mapping below.
                for (auto index : addresses) {
                    Json replacement;
                    const bool migrated = runtime.migrate_profile_archives({document.nodes[index], 1}, {&replacement, 1}, error);
                    require_with_context(migrated, error);
                    if (!replacement.is_null()) {
                        document.nodes[index]->swap(replacement);
                        normalized = true;
                    }
                }
                if (normalized) {
                    document.nodes.clear();
                    if (source.root.profile == SerializationProfile::instance) {
                        const bool remapped = detail::collect_workspace_snapshot_objects(world, document.graph, *document.source, document.nodes, error);
                        require_with_context(remapped, error);
                    } else {
                        document.nodes.push_back(document.source.get());
                    }
                }
            }
            document.events = staged.events_ - previous_events;
            const auto metrics = measure(*document.source, 0);
            if (normalized) {
                require_with_context(metrics.bytes <= workspace_document_limit && metrics.events <= catalog_area_json_events_limit - previous_events,
                    "Normalized checkpoint source exceeds document/event limits");
                document.events = metrics.events;
                staged.events_ = previous_events + metrics.events;
            } else {
                require_with_context(metrics.events == document.events, "Workspace checkpoint parser/encoding events disagree");
            }
            document.encoded_bytes = metrics.bytes;
            std::vector<uint32_t> address_order(document.nodes.size());
            std::iota(address_order.begin(), address_order.end(), 0u);
            std::ranges::sort(address_order, std::less<Json*>{}, [&](uint32_t n) { return document.nodes[n]; });
            document.depths.resize(document.nodes.size(), UINT32_MAX);
            collect_depths(*document.source, 0, document.nodes, address_order, document.depths);
            require_with_context(std::ranges::none_of(document.depths, [](uint32_t depth) { return depth == UINT32_MAX; }),
                "Workspace checkpoint graph node depth is missing");
            for (size_t n = 1; n < document.nodes.size(); ++n) {
                const auto handle = document.graph.nodes[n].object;
                const auto& object = native(objects, handle);
                const auto& value = document.nodes[n]->at("object");
                require_with_context(value.contains("uuid") && value.at("uuid").is_string(), "Workspace checkpoint descendant UUID is missing");
                const auto uuid = uuids::uuid::from_string(value.at("uuid").get_ref<const std::string&>());
                require_with_context(uuid && !uuid->is_nil() && *uuid == object.uuid, "Workspace checkpoint source/native UUID differs");
                const auto row = std::lower_bound(identity->objects().begin(), identity->objects().end(), *uuid,
                    [](const auto& entry, const uuids::uuid& id) { return entry.uuid < id; });
                require_with_context(row != identity->objects().end() && row->uuid == *uuid && row->object == handle,
                    "Workspace checkpoint UUID maps to a different native object");
            }
            document.live_order.resize(document.nodes.size());
            std::iota(document.live_order.begin(), document.live_order.end(), 0u);
            std::ranges::sort(document.live_order, {}, [&](uint32_t n) { return document.graph.nodes[n].object.to_ull(); });
            staged.documents_.push_back(std::move(document));
        }
        staged.ready_ = true;
        require_with_context(output.generation_ && output.generation_ != UINT64_MAX
                && output.baseline_generation_ && output.baseline_generation_ != UINT64_MAX,
            "Workspace checkpoint source generation exhausted");
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool PreparedWorkspaceCheckpointUpdates::prepare(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources, bool published, PreparedWorkspaceCheckpointUpdates& output, std::string& error,
    std::span<WorkspaceDocumentIdentities> structural_identities,
    std::span<const WorkspaceMembershipCheckpointBindings> bindings)
{
    ERRARE("[server/checkpoints] prepare updates owners={} primitive groups={} localized={} strrefs={} published={}",
        input.owners.size(), input.primitives.size(), input.localized.size(), input.strrefs.size(), published);
    error.clear();
    try {
        require_with_context(sources.ready_ && sources.service_generation_ == kernel::services().generation()
                && &runtime == &kernel::runtime() && &strings == &kernel::strings()
                && sources.runtime_generation_ == runtime_generation(runtime),
            "Workspace checkpoint staging/runtime is stale");
        require_with_context(kernel::config().profile() && input.profile == *kernel::config().profile(), "Workspace checkpoint profile changed");
        require_with_context(sources.generation_ && sources.generation_ != UINT64_MAX, "Workspace checkpoint source generation exhausted");
        const bool valid = validate_workspace_operations({&input, 1}, error);
        require_with_context(valid, error);
        require_with_context(input.memberships.empty()
                || (!published && bindings.size() == input.owners.size() && !structural_identities.empty()),
            "Membership operations require the lifecycle coordinator");
        PreparedWorkspaceCheckpointUpdates staged;
        staged.state_ = std::make_unique<State>();
        auto& state = *staged.state_;
        state.owner = &sources;
        state.runtime = &runtime;
        state.strings = &strings;
        state.generation = sources.generation_;
        state.service_generation = sources.service_generation_;
        state.runtime_generation = sources.runtime_generation_;
        state.profile = input.profile;
        state.events = sources.events_;
        for (const auto& document : sources.documents_) {
            state.metrics.push_back({document.encoded_bytes, document.events, false});
        }
        std::vector<ObjectHandle> owners(input.owners.size());
        const bool resolved = resolve_workspace_objects(kernel::objects(), sources.world_, identities, input.owners, owners, error);
        require_with_context(resolved, error);
        struct Object {
            Json* value = nullptr;
            uint32_t document = 0, depth = 0;
        };
        std::vector<Object> objects;
        for (size_t i = 0; i < owners.size(); ++i) {
            auto document = std::ranges::find(sources.documents_, input.owners[i].path, &WorkspaceCheckpointSources::Document::path);
            require_with_context(document != sources.documents_.end(), "Workspace operation path is not staged");
            const auto found = std::ranges::lower_bound(document->live_order, owners[i].to_ull(), {},
                [&](uint32_t n) { return document->graph.nodes[n].object.to_ull(); });
            require_with_context(found != document->live_order.end() && document->graph.nodes[*found].object == owners[i],
                "Workspace checkpoint owner is not in the source graph");
            objects.push_back({document->nodes[*found], static_cast<uint32_t>(document - sources.documents_.begin()), document->depths[*found]});
        }
        if (!input.tiles.empty()) {
            for (size_t i = 0; i < input.tile_grids.size(); ++i) {
                const auto& grid = input.tile_grids[i];
                const auto& object = objects[grid.owner];
                auto* area = kernel::objects().get<Area>(owners[grid.owner]);
                ERRARE("[server/checkpoints] tile grid={} path='{}' owner={}", i, std::string_view(input.owners[grid.owner].path), owners[grid.owner].to_ull());
                require_with_context(area && area->width == grid.width && area->height == grid.height
                        && area->tileset_resref == grid.tileset && area->tiles.size() == uint64_t(grid.width) * uint64_t(grid.height),
                    "Native checkpoint tile grid changed");
                const auto& source = *object.value;
                require_with_context(tile_integer(source.at("width")) == grid.width && tile_integer(source.at("height")) == grid.height
                        && source.at("tileset").is_string() && source.at("tileset").get_ref<const std::string&>() == grid.tileset.view()
                        && source.at("tiles").is_array() && source.at("tiles").size() == area->tiles.size(),
                    "CAF checkpoint tile grid changed");
            }
            std::vector<AreaTileFieldTarget> targets;
            targets.reserve(input.tiles.size());
            for (const auto& row : input.tiles) {
                targets.push_back({owners[input.tile_grids[row.grid].owner], row.cell, input.tile_fields[row.field].storage});
            }
            std::vector<uint32_t> order(targets.size());
            std::iota(order.begin(), order.end(), 0u);
            std::ranges::sort(order, [&](uint32_t a, uint32_t b) { return targets[a] < targets[b]; });
            std::vector<AreaTileFieldTarget> sorted(targets.size());
            for (size_t i = 0; i < order.size(); ++i) {
                sorted[i] = targets[order[i]];
            }
            std::vector<AreaTileFieldAssignment> captured(targets.size());
            const bool captured_ok = capture_area_tile_fields(sorted, captured, error);
            require_with_context(captured_ok, error);
            state.fields.reserve(targets.size());
            for (size_t i = 0; i < order.size(); ++i) {
                const auto& row = input.tiles[order[i]];
                const auto& grid = input.tile_grids[row.grid];
                const auto& object = objects[grid.owner];
                const auto name = tile_members[size_t(input.tile_fields[row.field].storage)];
                ERRARE("[server/checkpoints] tile path='{}' cell={} member='{}' expected={} desired={}",
                    std::string_view(input.owners[grid.owner].path), row.cell, name, row.expected, row.desired);
                require_with_context(captured[i].expected == (published ? row.desired : row.expected),
                    "Native checkpoint tile value differs from operation expectation");
                auto& tile = object.value->at("tiles").at(row.cell);
                require_with_context(tile.is_object() && (tile.contains(name) ? tile_integer(tile.at(name)) == row.expected : name == "liquid" && row.expected == 0),
                    "CAF checkpoint tile value differs from operation expectation");
                auto& destination = state.append_field(tile, name, object.document, object.depth + 3);
                replace(destination, row.desired, state.events);
            }
        }
        if (!input.placements.empty()) {
            std::vector<ObjectHandle> members(input.placement_items.size());
            if (!input.placement_items.empty()) {
                const bool members_resolved = resolve_workspace_objects(kernel::objects(), sources.world_, identities, input.placement_items, members, error);
                require_with_context(members_resolved, error);
            }
            std::array<InventoryPlacementTarget, inventory_placement_rows_limit> targets;
            std::array<InventoryPlacementAssignment, inventory_placement_rows_limit> captured;
            for (size_t i = 0; i < input.placements.size(); ++i) {
                const auto& row = input.placements[i];
                ObjectHandle item_handle{};
                if (row.item != UINT32_MAX) {
                    item_handle = members[row.item];
                } else {
                    const auto owner_handle = owners[row.owner];
                    const auto expected_pos = published ? row.desired : row.expected;
                    if (expected_pos.equipped()) {
                        const auto* creature = kernel::objects().get<Creature>(owner_handle);
                        require_with_context(creature != nullptr, "Blueprint equipment checkpoint owner is stale");
                        const auto* item_obj = get_equipped_item(creature, static_cast<EquipIndex>(expected_pos.equip_slot));
                        require_with_context(item_obj && item_obj->resref == row.ref_resref,
                            "Blueprint equipped checkpoint item differs from journal ResRef");
                        item_handle = item_obj->handle();
                    } else {
                        const auto* owner_obj = kernel::objects().get_object_base(owner_handle);
                        const auto* inv = owner_obj ? kernel::objects().components().find_inventory(*owner_obj) : nullptr;
                        require_with_context(inv != nullptr, "Blueprint inventory checkpoint owner has no inventory");
                        if (!published) {
                            require_with_context(row.ref_index < inv->items.size(), "Blueprint inventory checkpoint index is out of range");
                            const auto* item_obj = inventory_item_ptr(inv->items[row.ref_index]);
                            require_with_context(item_obj && item_obj->resref == row.ref_resref,
                                "Blueprint inventory checkpoint item differs from journal ResRef");
                            item_handle = item_obj->handle();
                        } else {
                            // After native publication of an equip/unequip, locate the matching ResRef at expected_pos.
                            for (const auto& entry : inv->items) {
                                const auto* item_obj = inventory_item_ptr(entry);
                                if (item_obj && item_obj->resref == row.ref_resref
                                    && entry.pos_x == expected_pos.x && entry.pos_y == expected_pos.y) {
                                    item_handle = item_obj->handle();
                                    break;
                                }
                            }
                            require_with_context(item_handle != ObjectHandle{}, "Blueprint inventory checkpoint item missing after publication");
                        }
                    }
                }
                targets[i] = {owners[row.owner], item_handle};
            }
            const bool placements_captured = capture_inventory_placements(std::span{targets}.first(input.placements.size()),
                std::span{captured}.first(input.placements.size()), error);
            require_with_context(placements_captured, error);
            for (size_t i = 0; i < input.placements.size(); ++i) {
                const auto& row = input.placements[i];
                require_with_context(captured[i].expected == (published ? row.desired : row.expected),
                    "Native placement differs from checkpoint operation expectation");
            }

            // Partition participating owners into grid-only vs equipment-involving passes.
            std::vector<uint32_t> equip_owners;
            for (const auto& row : input.placements) {
                if ((row.expected.equipped() || row.desired.equipped())
                    && std::ranges::find(equip_owners, row.owner) == equip_owners.end()) {
                    equip_owners.push_back(row.owner);
                }
            }
            std::vector<uint32_t> structural_docs;
            for (size_t i = 0; i < input.placements.size(); ++i) {
                const auto& row = input.placements[i];
                if (std::ranges::find(equip_owners, row.owner) != equip_owners.end()) { continue; }
                const auto& owner = objects[row.owner];
                auto& document = sources.documents_[owner.document];
                ERRARE("[server/checkpoints] placement={} path='{}' owner={} item={}", i,
                    std::string_view{document.path}, targets[i].owner.to_ull(), targets[i].item.to_ull());
                if (row.item == UINT32_MAX) {
                    require_with_context(document.graph.profile == SerializationProfile::blueprint,
                        "Reference placement requires a standalone blueprint document");
                    auto& inventory = owner.value->at("components").at("inventory");
                    require_with_context(inventory.is_array() && row.ref_index < inventory.size(),
                        "Blueprint placement source inventory row is missing");
                    auto& member = inventory[row.ref_index];
                    require_with_context(member.is_object() && member.contains("item") && member.at("item").is_string()
                            && member.at("item").get_ref<const std::string&>() == row.ref_resref.view(),
                        "Blueprint placement source row identifies a different item");
                    auto& position = state.field(member, "position", owner.document, owner.depth + 4);
                    require_with_context(position.is_array() && position.size() == 2
                            && position[0].is_number_integer() && position[1].is_number_integer()
                            && position[0] == row.expected.x && position[1] == row.expected.y,
                        "Blueprint placement source coordinates differ from operation expectation");
                    replace(position, Json::array({row.desired.x, row.desired.y}), state.events);
                } else {
                    const auto found = std::ranges::lower_bound(document.live_order, targets[i].item.to_ull(), {},
                        [&](uint32_t n) { return document.graph.nodes[n].object.to_ull(); });
                    require_with_context(found != document.live_order.end() && document.graph.nodes[*found].object == targets[i].item,
                        "Placement item is not in checkpoint source graph");
                    const auto index = *found;
                    const auto& node = document.graph.nodes[index];
                    require_with_context(node.collection == WorkspaceCollection::inventory && !node.reference
                            && node.parent < document.graph.nodes.size() && document.graph.nodes[node.parent].object == targets[i].owner,
                        "Placement source membership differs from operation owner");
                    auto& inventory = owner.value->at("components").at("inventory");
                    require_with_context(inventory.is_array() && node.index < inventory.size(), "Placement source inventory row is missing");
                    auto& member = inventory[node.index];
                    require_with_context(member.is_object() && member.contains("item") && &member.at("item") == document.nodes[index],
                        "Placement source row identifies a different item");
                    auto& position = state.field(member, "position", owner.document, document.depths[index]);
                    require_with_context(position.is_array() && position.size() == 2
                            && position[0].is_number_integer() && position[1].is_number_integer()
                            && position[0] == row.expected.x && position[1] == row.expected.y,
                        "Placement source coordinates differ from operation expectation");
                    replace(position, Json::array({row.desired.x, row.desired.y}), state.events);
                }
            }
            for (const auto owner_idx : equip_owners) {
                const auto& owner = objects[owner_idx];
                auto& document = sources.documents_[owner.document];
                const bool blueprint = document.graph.profile == SerializationProfile::blueprint;
                auto& components = owner.value->at("components");
                require_with_context(components.is_object(), "Equipment checkpoint owner has no components object");
                const size_t inv_idx = state.field_index(components, "inventory", owner.document, owner.depth + 2);
                if (state.fields[inv_idx].replacement.is_null()) {
                    replace(state.fields[inv_idx].replacement, Json::array(), state.events);
                }
                require_with_context(state.fields[inv_idx].replacement.is_array(), "Equipment checkpoint inventory source is not an array");
                const size_t eq_idx = state.field_index(components, "equipment", owner.document, owner.depth + 2);
                if (state.fields[eq_idx].replacement.is_null()) {
                    replace(state.fields[eq_idx].replacement, Json::object(), state.events);
                }
                require_with_context(state.fields[eq_idx].replacement.is_object(), "Equipment checkpoint equipment source is not an object");

                Json next_inv = state.fields[inv_idx].replacement;
                Json next_eq = state.fields[eq_idx].replacement;
                std::vector<size_t> row_indices;
                for (size_t i = 0; i < input.placements.size(); ++i) {
                    if (input.placements[i].owner == owner_idx) { row_indices.push_back(i); }
                }
                std::vector<Json> payloads(row_indices.size());
                std::vector<size_t> remove_inv_indices;
                for (size_t r = 0; r < row_indices.size(); ++r) {
                    const size_t i = row_indices[r];
                    const auto& row = input.placements[i];
                    if (blueprint) {
                        require_with_context(row.item == UINT32_MAX, "Blueprint equipment placement requires reference row");
                        if (row.expected.equipped()) {
                            const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(row.expected.equip_slot))};
                            require_with_context(next_eq.contains(slot_name) && next_eq.at(slot_name).is_string()
                                    && next_eq.at(slot_name).get_ref<const std::string&>() == row.ref_resref.view(),
                                "Blueprint equipment source slot differs from operation expectation");
                            payloads[r] = std::string{row.ref_resref.view()};
                            next_eq.erase(slot_name);
                        } else {
                            require_with_context(row.ref_index < next_inv.size() && next_inv[row.ref_index].is_object()
                                    && next_inv[row.ref_index].contains("item") && next_inv[row.ref_index].at("item").is_string()
                                    && next_inv[row.ref_index].at("item").get_ref<const std::string&>() == row.ref_resref.view()
                                    && next_inv[row.ref_index].at("position") == Json::array({row.expected.x, row.expected.y}),
                                "Blueprint inventory source row differs from operation expectation");
                            payloads[r] = std::string{row.ref_resref.view()};
                            if (row.desired.equipped()) { remove_inv_indices.push_back(row.ref_index); }
                        }
                    } else {
                        require_with_context(row.item != UINT32_MAX, "Instance equipment placement requires authored item UUID");
                        const auto expected_uuid = uuids::to_string(input.placement_items[row.item].uuid);
                        if (row.expected.equipped()) {
                            const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(row.expected.equip_slot))};
                            require_with_context(next_eq.contains(slot_name) && next_eq.at(slot_name).is_object()
                                    && next_eq.at(slot_name).at("object").at("uuid").get_ref<const std::string&>() == expected_uuid,
                                "Instance equipment source slot differs from operation expectation");
                            payloads[r] = std::move(next_eq.at(slot_name));
                            next_eq.erase(slot_name);
                        } else {
                            size_t found_idx = next_inv.size();
                            for (size_t k = 0; k < next_inv.size(); ++k) {
                                if (next_inv[k].is_object() && next_inv[k].contains("item") && next_inv[k].at("item").is_object()
                                    && next_inv[k].at("item").at("object").at("uuid").get_ref<const std::string&>() == expected_uuid) {
                                    require_with_context(found_idx == next_inv.size(), "Duplicate instance inventory UUID");
                                    found_idx = k;
                                }
                            }
                            require_with_context(found_idx < next_inv.size()
                                    && next_inv[found_idx].at("position") == Json::array({row.expected.x, row.expected.y}),
                                "Instance inventory source row differs from operation expectation");
                            if (row.desired.equipped()) {
                                payloads[r] = std::move(next_inv[found_idx].at("item"));
                                remove_inv_indices.push_back(found_idx);
                            }
                        }
                    }
                }
                std::ranges::sort(remove_inv_indices, std::greater<>{});
                for (const auto idx : remove_inv_indices) {
                    next_inv.erase(next_inv.begin() + idx);
                }
                for (size_t r = 0; r < row_indices.size(); ++r) {
                    const size_t i = row_indices[r];
                    const auto& row = input.placements[i];
                    if (row.desired.equipped()) {
                        const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(row.desired.equip_slot))};
                        require_with_context(!next_eq.contains(slot_name), "Equipment checkpoint destination slot is occupied");
                        next_eq[slot_name] = std::move(payloads[r]);
                    } else if (row.expected.equipped()) {
                        next_inv.push_back(Json{{"item", std::move(payloads[r])}, {"position", {row.desired.x, row.desired.y}}});
                    } else {
                        // Grid-to-grid row on an owner that also had an equipment change.
                        if (blueprint) {
                            // Re-locate by expected position + resref after removals.
                            size_t found_idx = next_inv.size();
                            for (size_t k = 0; k < next_inv.size(); ++k) {
                                if (next_inv[k].at("item").get_ref<const std::string&>() == row.ref_resref.view()
                                    && next_inv[k].at("position") == Json::array({row.expected.x, row.expected.y})) {
                                    found_idx = k;
                                    break;
                                }
                            }
                            require_with_context(found_idx < next_inv.size(), "Blueprint inventory row missing after equipment removal");
                            next_inv[found_idx]["position"] = {row.desired.x, row.desired.y};
                        } else {
                            const auto expected_uuid = uuids::to_string(input.placement_items[row.item].uuid);
                            size_t found_idx = next_inv.size();
                            for (size_t k = 0; k < next_inv.size(); ++k) {
                                if (next_inv[k].at("item").at("object").at("uuid").get_ref<const std::string&>() == expected_uuid) {
                                    found_idx = k;
                                    break;
                                }
                            }
                            require_with_context(found_idx < next_inv.size(), "Instance inventory row missing after equipment removal");
                            next_inv[found_idx]["position"] = {row.desired.x, row.desired.y};
                        }
                    }
                }
                replace(state.fields[inv_idx].replacement, std::move(next_inv), state.events);
                replace(state.fields[eq_idx].replacement, std::move(next_eq), state.events);
                if (!blueprint && std::ranges::find(structural_docs, owner.document) == structural_docs.end()) {
                    structural_docs.push_back(owner.document);
                }
            }
            // Rebuild staged graph/node pointers for CAF documents whose inventory/equipment arrays were replaced.
            for (const auto doc_idx : structural_docs) {
                auto& document = sources.documents_[doc_idx];
                State::Structural structural;
                structural.document = doc_idx;
                structural.candidate.graph = document.graph;
                structural.candidate.nodes = document.nodes;
                structural.depths = document.depths;
                structural.live_order = document.live_order;
                // Remap every replaced inventory/equipment subtree by UUID.
                const auto remap_subtree = [&](auto& self, Json& node_json, uint32_t depth) -> void {
                    if (!node_json.is_object() || !node_json.contains("object") || !node_json.at("object").is_object()) { return; }
                    const auto& obj = node_json.at("object");
                    if (!obj.contains("uuid") || !obj.at("uuid").is_string()) { return; }
                    const auto parsed = uuids::uuid::from_string(obj.at("uuid").get_ref<const std::string&>());
                    if (!parsed || parsed->is_nil()) { return; }
                    const auto doc_id = std::ranges::find(identities, document.path, &WorkspaceDocumentIdentities::path);
                    require_with_context(doc_id != identities.end(), "Equipment structural identity table missing");
                    const auto id_row = std::lower_bound(doc_id->objects().begin(), doc_id->objects().end(), *parsed,
                        [](const auto& entry, const uuids::uuid& u) { return entry.uuid < u; });
                    require_with_context(id_row != doc_id->objects().end() && id_row->uuid == *parsed, "Equipment structural UUID missing");
                    const auto live_found = std::ranges::lower_bound(structural.live_order, id_row->object.to_ull(), {},
                        [&](uint32_t n) { return structural.candidate.graph.nodes[n].object.to_ull(); });
                    require_with_context(live_found != structural.live_order.end()
                            && structural.candidate.graph.nodes[*live_found].object == id_row->object,
                        "Equipment structural node missing");
                    structural.candidate.nodes[*live_found] = &node_json;
                    structural.depths[*live_found] = depth;
                    if (node_json.contains("components") && node_json.at("components").is_object()) {
                        auto& comps = node_json.at("components");
                        if (comps.contains("inventory") && comps.at("inventory").is_array()) {
                            for (auto& entry : comps.at("inventory")) {
                                if (entry.is_object() && entry.contains("item")) {
                                    self(self, entry.at("item"), depth + 4);
                                }
                            }
                        }
                    }
                };
                for (const auto owner_idx : equip_owners) {
                    const auto& owner = objects[owner_idx];
                    if (owner.document != doc_idx) { continue; }
                    auto* comps_map = &owner.value->at("components").get_ref<Json::object_t&>();
                    for (auto& field : state.fields) {
                        if (field.document != doc_idx || field.parent != comps_map) { continue; }
                        if (field.name == "inventory" && field.replacement.is_array()) {
                            for (size_t k = 0; k < field.replacement.size(); ++k) {
                                auto& entry = field.replacement[k];
                                auto& item_json = entry.at("item");
                                remap_subtree(remap_subtree, item_json, owner.depth + 4);
                                const auto parsed = uuids::uuid::from_string(item_json.at("object").at("uuid").get_ref<const std::string&>());
                                const auto doc_id = std::ranges::find(identities, document.path, &WorkspaceDocumentIdentities::path);
                                const auto id_row = std::lower_bound(doc_id->objects().begin(), doc_id->objects().end(), *parsed,
                                    [](const auto& e, const uuids::uuid& u) { return e.uuid < u; });
                                const auto live_found = std::ranges::lower_bound(structural.live_order, id_row->object.to_ull(), {},
                                    [&](uint32_t n) { return structural.candidate.graph.nodes[n].object.to_ull(); });
                                auto& gnode = structural.candidate.graph.nodes[*live_found];
                                gnode.collection = WorkspaceCollection::inventory;
                                gnode.index = static_cast<uint32_t>(k);
                                gnode.x = entry.at("position")[0].get<uint16_t>();
                                gnode.y = entry.at("position")[1].get<uint16_t>();
                            }
                        } else if (field.name == "equipment" && field.replacement.is_object()) {
                            for (uint32_t s = 0; s < 18; ++s) {
                                const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(s))};
                                auto it = field.replacement.find(slot_name);
                                if (it == field.replacement.end() || !it->is_object()) { continue; }
                                remap_subtree(remap_subtree, *it, owner.depth + 3);
                                const auto parsed = uuids::uuid::from_string(it->at("object").at("uuid").get_ref<const std::string&>());
                                const auto doc_id = std::ranges::find(identities, document.path, &WorkspaceDocumentIdentities::path);
                                const auto id_row = std::lower_bound(doc_id->objects().begin(), doc_id->objects().end(), *parsed,
                                    [](const auto& e, const uuids::uuid& u) { return e.uuid < u; });
                                const auto live_found = std::ranges::lower_bound(structural.live_order, id_row->object.to_ull(), {},
                                    [&](uint32_t n) { return structural.candidate.graph.nodes[n].object.to_ull(); });
                                auto& gnode = structural.candidate.graph.nodes[*live_found];
                                gnode.collection = WorkspaceCollection::equipment;
                                gnode.index = s;
                                gnode.x = 0;
                                gnode.y = 0;
                            }
                        }
                    }
                }
                state.structural.push_back(std::move(structural));
            }
        }
        std::vector<PrimitiveField> fields;
        for (const auto& field : input.primitive_fields) {
            fields.push_back(primitive_field(runtime, field));
        }
        smalls::JsonSerializer serializer{&runtime};
        size_t dependency_element = 0;
        std::array<size_t, 3> dependency_offsets{};
        for (const auto& group : input.dependencies.fields) {
            const auto& descriptor = input.primitive_fields[group.field];
            const auto& field = fields[group.field];
            ERRARE("[server/checkpoints] dependency path='{}' schema='{}' field='{}'",
                std::string_view{input.owners[group.owner].path}, std::string_view{descriptor.schema}, std::string_view{descriptor.field.name});
            const bool native_storage = field.native_storage != smalls::PropsetNativeStorage::propset;
            const auto ref = native_storage ? smalls::Value{} : runtime.find_propset_ref(field.schema, owners[group.owner]);
            require_with_context(native_storage || ref.type_id != smalls::invalid_type_id, "Workspace dependency component is absent");
            auto& offset = dependency_offsets[static_cast<size_t>(descriptor.field.primitive)];
            for (size_t n = 0; n < group.count; ++n) {
                const auto index = input.dependencies.elements[dependency_element++];
                const auto current = native_storage
                    ? native_primitive_value(owners[group.owner], field, index)
                    : primitive_value(runtime, serializer, ref, field, index);
                check_value(current, descriptor.field.primitive, input.dependencies.expected, offset++);
            }
        }
        size_t element = 0;
        std::array<size_t, 3> offsets{};
        for (const auto& group : input.primitives) {
            const auto& descriptor = input.primitive_fields[group.field];
            const auto& field = fields[group.field];
            const bool native_storage = field.native_storage != smalls::PropsetNativeStorage::propset;
            const auto ref = native_storage ? smalls::Value{} : runtime.find_propset_ref(field.schema, owners[group.owner]);
            require_with_context(native_storage || ref.type_id != smalls::invalid_type_id, "Workspace checkpoint primitive component is absent");
            const auto& object = objects[group.owner];
            Json* parent = nullptr;
            std::string_view json_field_name = descriptor.field.name;
            uint32_t parent_depth = object.depth + 2u;
            uint32_t area_flag_mask = 0;
            if (field.native_storage == smalls::PropsetNativeStorage::item_visuals) {
                auto& components = object.value->at("components");
                auto& visuals = components.at("item_visuals");
                require_with_context(components.is_object() && visuals.is_object(), "Workspace item visual source has no item_visuals component");
                parent = &visuals;
                parent_depth = object.depth + 3u;
            } else if (field.native_storage == smalls::PropsetNativeStorage::area_fields) {
                const auto* spec = object_native_field_spec(ObjectNativeFieldKind::area, field.native_field);
                require_with_context(spec != nullptr, "Workspace checkpoint Area field spec is missing");
                if (spec->in_weather_object) {
                    auto& weather = object.value->at("weather");
                    require_with_context(weather.is_object(), "Workspace Area source has no weather object");
                    parent = &weather;
                    parent_depth = object.depth + 2u;
                } else if (spec->area_flag_mask != 0) {
                    parent = object.value;
                    json_field_name = "flags";
                    parent_depth = object.depth + 1u;
                    area_flag_mask = spec->area_flag_mask;
                } else {
                    parent = object.value;
                    parent_depth = object.depth + 1u;
                }
            } else if (field.native_storage == smalls::PropsetNativeStorage::module_fields) {
                parent = object.value;
                parent_depth = object.depth + 1u;
            } else {
                parent = &object.value->at(descriptor.schema);
            }
            auto& destination = state.field(*parent, json_field_name, object.document, parent_depth);
            if (descriptor.field.shape == smalls::PropsetFieldShape::fixed_array) {
                if (native_storage) {
                    require_with_context(destination.is_array() && destination.size() == descriptor.field.extent,
                        "Workspace checkpoint native array shape differs from source");
                } else {
                    if (destination.is_null()) { replace(destination, Json::array(), state.events); }
                    require_with_context(destination.is_array() && destination.size() <= descriptor.field.extent,
                        "Workspace checkpoint fixed array shape differs from source");
                }
            }
            auto& offset = offsets[static_cast<size_t>(descriptor.field.primitive)];
            for (size_t n = 0; n < group.count; ++n) {
                const auto index = input.elements[element++];
                const auto current = native_storage
                    ? native_primitive_value(owners[group.owner], field, index)
                    : primitive_value(runtime, serializer, ref, field, index);
                check_value(current, descriptor.field.primitive, published ? input.after : input.before, offset);
                auto value = desired_value(descriptor.field.primitive, input.after, offset++);
                if (area_flag_mask != 0) {
                    require_with_context(destination.is_number_unsigned() || destination.is_number_integer(),
                        "Workspace checkpoint Area flags field is not an integer");
                    uint32_t bits = destination.get<uint32_t>();
                    if (value.get<int32_t>() != 0) {
                        bits |= area_flag_mask;
                    } else {
                        bits &= ~area_flag_mask;
                    }
                    replace(destination, Json(bits), state.events);
                } else if (descriptor.field.shape == smalls::PropsetFieldShape::scalar) {
                    replace(destination, std::move(value), state.events);
                } else {
                    const auto missing = index < destination.size() ? 0 : index + 1 - destination.size();
                    charge_events(state.events, missing); // All added elements are scalar values.
                    while (destination.size() <= index) {
                        destination.push_back(primitive_value(runtime, serializer, ref, field, static_cast<uint32_t>(destination.size())));
                    }
                    replace(destination[index], std::move(value), state.events);
                }
            }
        }

        std::array<size_t, 4> array_before_offsets{}, array_after_offsets{};
        for (const auto& row : input.arrays) {
            const auto& descriptor = input.primitive_fields[row.field];
            const auto& field = fields[row.field];
            const auto& object = objects[row.owner];
            ERRARE("[server/checkpoints] array owner={} schema='{}' field='{}' before={} after={}",
                owners[row.owner].to_ull(), std::string_view{descriptor.schema}, std::string_view{descriptor.field.name}, row.before_count, row.after_count);
            const auto column = static_cast<size_t>(descriptor.field.primitive);
            const auto before_offset = array_before_offsets[column], after_offset = array_after_offsets[column];
            const smalls::PropsetFieldRequest request{field.schema, field.definition->field_index(descriptor.field.name)};
            smalls::PropsetFieldBindings array_bindings;
            const bool described = runtime.describe_propset_fields({&request, 1}, array_bindings, error);
            require_with_context(described, error);
            const auto count = published ? row.after_count : row.before_count;
            const auto offset = published ? after_offset : before_offset;
            const auto& expected = published ? input.array_after : input.array_before;
            for (uint32_t first = 0;;) {
                const smalls::PropsetFieldSelection selection{owners[row.owner], 0, first,
                    std::max(1u, std::min(smalls::propset_snapshot_page_limit, count - first))};
                smalls::PropsetSnapshot snapshot;
                const bool captured = runtime.capture_propset_fields(array_bindings, {&selection, 1}, snapshot, error);
                require_with_context(captured, error);
                const auto& page = snapshot.fields.front();
                require_with_context(page.present && page.total == count && page.count == std::min(selection.count, count - first),
                    "Native checkpoint array length differs from operation expectation");
                const auto compare = [&]<typename T>(const std::vector<T>& actual, const std::vector<T>& wanted) {
                    const auto selected = std::span{wanted}.subspan(offset + first, page.count);
                    if constexpr (std::is_same_v<T, std::string>) {
                        require_with_context(std::ranges::equal(actual, selected), "Native checkpoint array references differ from operation expectation");
                    } else {
                        require_with_context(std::ranges::equal(std::as_bytes(std::span{actual}), std::as_bytes(selected)),
                            "Native checkpoint array values differ from operation expectation");
                    }
                };
                switch (descriptor.field.primitive) {
                case smalls::PropsetPrimitive::integer:
                    compare(snapshot.integers, expected.integers);
                    break;
                case smalls::PropsetPrimitive::real:
                    compare(snapshot.reals, expected.reals);
                    break;
                case smalls::PropsetPrimitive::boolean:
                    compare(snapshot.booleans, expected.booleans);
                    break;
                case smalls::PropsetPrimitive::resref:
                    compare(snapshot.resources, expected.resources);
                    break;
                }
                first += page.count;
                if (first == count) { break; }
            }
            auto& destination = state.field(object.value->at(descriptor.schema), descriptor.field.name, object.document, object.depth + 2);
            require_with_context((destination.is_null() && row.before_count == 0)
                    || (destination.is_array() && destination.size() == row.before_count),
                "Checkpoint source array length differs from operation expectation");
            for (size_t i = 0; i < row.before_count; ++i) {
                check_value(destination[i], descriptor.field.primitive, input.array_before, before_offset + i);
            }
            auto replacement = Json::array();
            replacement.get_ref<Json::array_t&>().reserve(row.after_count);
            for (size_t i = 0; i < row.after_count; ++i) {
                replacement.push_back(desired_value(descriptor.field.primitive, input.array_after, after_offset + i));
            }
            replace(destination, std::move(replacement), state.events);
            array_before_offsets[column] += row.before_count;
            array_after_offsets[column] += row.after_count;
        }

        for (const auto& row : input.records) {
            const auto& descriptor = input.record_fields[row.field];
            const auto owner = owners[row.owner];
            ERRARE("[server/checkpoints] record owner={} schema='{}' field='{}' before={} after={}",
                owner.to_ull(), std::string_view{descriptor.schema}, std::string_view{descriptor.field}, row.expected.count, row.desired.count);
            smalls::PropsetFieldRequest request;
            const bool native_item_properties = smalls::resolve_native_propset_field(descriptor.schema, descriptor.field, request)
                && request.native_storage == smalls::PropsetNativeStorage::item_properties;
            if (native_item_properties) {
                require_with_context(descriptor.object_type == ObjectType::item && owner.type == ObjectType::item,
                    "Checkpoint native item properties owner or schema mismatch");
            } else {
                const auto schema = runtime.type_id(descriptor.schema, false);
                const auto* definition = runtime.get_struct_def(schema);
                require_with_context(definition && definition->is_propset && !definition->is_transient
                        && definition->propset_object_type == descriptor.object_type,
                    "Checkpoint record propset description changed");
                request = {schema, definition->field_index(descriptor.field)};
            }
            smalls::PropsetRecordBindings record_bindings;
            const bool described = runtime.describe_propset_records({&request, 1}, record_bindings, error);
            require_with_context(described, error);
            const auto& layout = record_bindings.fields().front().layout;
            require_with_context(layout.schema == descriptor.record_schema && layout.columns == descriptor.columns,
                "Checkpoint record columns changed");
            const auto expected = record_rows(descriptor.columns, row.expected);
            const auto desired = record_rows(descriptor.columns, row.desired);
            const auto& wanted = published ? desired : expected;
            for (uint32_t first = 0;;) {
                const smalls::PropsetFieldSelection selection{owner, 0, first, smalls::record_snapshot_page_limit};
                smalls::RecordPage page;
                const bool captured = runtime.capture_propset_records(record_bindings, {&selection, 1}, {&page, 1}, error);
                require_with_context(captured, error);
                require_with_context(page.total == wanted.size() && page.first == first,
                    "Native checkpoint record length differs from operation expectation");
                const auto actual = record_rows(page.columns, page);
                for (size_t i = 0; i < actual.size(); ++i) {
                    // JSON number equality loses signed zero; canonical dumps retain it.
                    require_with_context(actual[i].dump() == wanted.at(first + i).dump(),
                        "Native checkpoint record values differ from operation expectation");
                }
                first += page.count;
                if (first == page.total) { break; }
                require_with_context(page.count, "Checkpoint record capture made no progress");
            }
            const auto& object = objects[row.owner];
            if (native_item_properties) {
                const auto to_component_json = [](const Json& rows) {
                    Json result = Json::array();
                    result.get_ref<Json::array_t&>().reserve(rows.size());
                    for (const auto& entry : rows) {
                        result.push_back({
                            {"type", entry.at("prop_type")},
                            {"subtype", entry.at("subtype")},
                            {"cost_table", entry.at("cost_table")},
                            {"cost_value", entry.at("cost_value")},
                            {"param_table", entry.at("param_table")},
                            {"param_value", entry.at("param_value")},
                            {"tag", entry.at("tag")},
                        });
                    }
                    return result;
                };
                const auto expected_json = to_component_json(expected);
                const auto desired_json = to_component_json(desired);
                auto& components = state.field(*object.value, "components", object.document, object.depth + 1);
                require_with_context(components.is_object(), "Workspace item property source has no components object");
                auto& destination = state.field(components, "item_properties", object.document, object.depth + 2);
                if (!((destination.is_null() && expected_json.empty()) || destination.dump() == expected_json.dump())) {
                    require_with_context(false,
                        fmt::format("Checkpoint item_properties differs from operation expectation: source type={}, source rows={}, expected rows={}, document={}",
                            destination.type_name(), destination.size(), expected_json.size(), object.document));
                }
                replace(destination, desired_json, state.events);
            } else {
                auto& destination = state.field(object.value->at(descriptor.schema), descriptor.field, object.document, object.depth + 2);
                if (!((destination.is_null() && expected.empty()) || destination.dump() == expected.dump())) {
                    require_with_context(false,
                        fmt::format("Checkpoint source record differs from operation expectation: source type={}, source rows={}, expected rows={}, document={}",
                            destination.type_name(), destination.size(), expected.size(), object.document));
                }
                replace(destination, desired, state.events);
            }
        }

        std::vector<ObjectLocalizedTextSelection> selected;
        std::vector<ObjectLocStringTarget> selected_strrefs;
        for (const auto& row : input.localized) {
            const auto [language, feminine] = Language::to_base_id(row.translation);
            selected.push_back({text_target(runtime, owners[row.owner], input.text_fields[row.field]), language, feminine});
        }
        for (const auto& row : input.strrefs) {
            selected_strrefs.push_back(text_target(runtime, owners[row.owner], input.text_fields[row.field]));
        }
        std::vector<ObjectLocalizedTextAssignment> localized(selected.size());
        std::vector<ObjectStrrefAssignment> strrefs(selected_strrefs.size());
        const bool captured = capture_object_text_assignments(runtime, strings, selected, selected_strrefs, localized, strrefs, error);
        require_with_context(captured, error);
        for (size_t i = 0; i < input.localized.size(); ++i) {
            const auto& row = input.localized[i];
            const auto& current = localized[i];
            require_with_context(current.expected_present == (published ? row.desired_present : row.expected_present)
                    && current.expected == (published ? row.desired : row.expected),
                "Workspace checkpoint localized value differs from operation expectation");
            const auto& object = objects[row.owner];
            const auto target = text_destination(*object.value, object.depth, owners[row.owner].type, input.text_fields[row.field]);
            auto& destination = state.field(*target.parent, target.name, object.document, target.depth);
            ensure_text(runtime, current.target, destination, state.events);
            auto& translations = destination.at("strings");
            size_t found = translations.size();
            for (size_t n = 0; n < translations.size(); ++n) {
                if (translations[n].at("lang") != row.translation) { continue; }
                require_with_context(found == translations.size(), "Duplicate selected workspace checkpoint translation");
                found = n;
            }
            if (row.desired_present) {
                if (found < translations.size()) {
                    replace(translations[found].at("string"), row.desired, state.events);
                } else {
                    LocString text;
                    text.add(current.language, row.desired, current.feminine);
                    Json encoded = text;
                    auto added = std::move(encoded.at("strings").front());
                    charge_events(state.events, json_events(added));
                    translations.push_back(std::move(added));
                }
            } else if (found < translations.size()) {
                charge_events(state.events, 0, json_events(translations[found]));
                translations.erase(translations.begin() + found);
            }
        }
        for (size_t i = 0; i < input.strrefs.size(); ++i) {
            const auto& row = input.strrefs[i];
            require_with_context(strrefs[i].expected == (published ? row.desired : row.expected), "Workspace checkpoint StrRef differs from operation expectation");
            const auto& object = objects[row.owner];
            const auto target = text_destination(*object.value, object.depth, owners[row.owner].type, input.text_fields[row.field]);
            auto& destination = state.field(*target.parent, target.name, object.document, target.depth);
            ensure_text(runtime, strrefs[i].target, destination, state.events);
            replace(destination.at("strref"), row.desired, state.events);
        }
        std::vector<ObjectStringTarget> plain_targets;
        plain_targets.reserve(input.strings.size());
        for (const auto& row : input.strings) {
            plain_targets.push_back(plain_string_target(runtime, owners[row.owner], input.text_fields[row.field]));
        }
        std::vector<ObjectStringAssignment> plain(plain_targets.size());
        const bool plain_captured = capture_object_strings(plain_targets, plain, error);
        require_with_context(plain_captured, error);
        for (size_t i = 0; i < input.strings.size(); ++i) {
            const auto& row = input.strings[i];
            ERRARE("[server/checkpoints] plain string={} owner={} field={}", i, row.owner, row.field);
            require_with_context(plain[i].expected == (published ? row.desired : row.expected),
                "Workspace checkpoint plain string differs from operation expectation");
            const auto& object = objects[row.owner];
            const auto target = text_destination(*object.value, object.depth, owners[row.owner].type, input.text_fields[row.field]);
            auto& destination = state.field(*target.parent, target.name, object.document, target.depth);
            replace(destination, row.desired, state.events);
        }
        std::vector<ObjectSpatialTarget> spatial_targets;
        for (const auto& row : input.spatial) {
            spatial_targets.push_back({owners[row.owner], row.field});
        }
        std::vector<ObjectSpatialAssignment> spatial(spatial_targets.size());
        const bool spatial_captured = capture_object_spatial_fields(spatial_targets, spatial, error);
        require_with_context(spatial_captured, error);
        for (size_t i = 0; i < input.spatial.size(); ++i) {
            const auto& row = input.spatial[i];
            ERRARE("[server/checkpoints] spatial={} owner={} field={}", i, row.owner, uint32_t(row.field));
            const auto expected = published ? row.desired : row.expected;
            for (int component = 0; component < 3; ++component) {
                require_with_context(std::bit_cast<uint32_t>(spatial[i].expected[component]) == std::bit_cast<uint32_t>(expected[component]),
                    "Workspace checkpoint spatial value differs from operation expectation");
            }
            const auto& object = objects[row.owner];
            auto& components = object.value->at("components");
            auto& location = components.at("location");
            require_with_context(components.is_object() && location.is_object(), "Workspace spatial source has no instance location");
            const bool scale = row.field == ObjectSpatialField::scale;
            const auto name = scale ? "scale" : row.field == ObjectSpatialField::position ? "position"
                                                                                          : "orientation";
            auto& destination = state.field(scale ? components : location, name, object.document, object.depth + (scale ? 2 : 3));
            replace(destination, Json::array({row.desired.x, row.desired.y, row.desired.z}), state.events);
        }
        std::vector<ObjectHandle> spawn_owners;
        for (const auto& row : input.spawns) {
            spawn_owners.push_back(owners[row.owner]);
        }
        std::vector<ObjectSpawnAssignment> spawns(spawn_owners.size());
        const bool spawns_captured = capture_object_spawn_points(spawn_owners, spawns, error);
        require_with_context(spawns_captured, error);
        for (size_t i = 0; i < input.spawns.size(); ++i) {
            const auto& row = input.spawns[i];
            ERRARE("[server/checkpoints] spawn={} owner={}", i, row.owner);
            const auto& expected = published ? row.desired : row.expected;
            const auto& current = spawns[i].expected;
            require_with_context(current.size() == expected.size(), "Workspace checkpoint spawn count differs from operation expectation");
            for (size_t point = 0; point < expected.size(); ++point) {
                for (int component = 0; component < 3; ++component) {
                    require_with_context(std::bit_cast<uint32_t>(current[point].position[component]) == std::bit_cast<uint32_t>(expected[point].position[component]),
                        "Workspace checkpoint spawn position differs from operation expectation");
                }
                require_with_context(std::bit_cast<uint32_t>(current[point].orientation) == std::bit_cast<uint32_t>(expected[point].orientation),
                    "Workspace checkpoint spawn orientation differs from operation expectation");
            }
            const auto& object = objects[row.owner];
            auto& components = object.value->at("components");
            require_with_context(components.is_object(), "Workspace spawn source has no components");
            auto& destination = state.field(components, "spawn_points", object.document, object.depth + 2);
            Json points = Json::array();
            for (const auto& point : row.desired) {
                points.push_back({{"position", {point.position.x, point.position.y, point.position.z}}, {"orientation", point.orientation}});
            }
            replace(destination, std::move(points), state.events);
        }
        std::vector<ScalarVariableTarget> variable_targets;
        for (const auto& row : input.variables) {
            variable_targets.push_back({owners[row.owner], row.values.expected.name, row.values.expected.type});
        }
        std::vector<ScalarVariableAssignment> variables(variable_targets.size());
        const bool variables_captured = capture_scalar_variable_assignments(kernel::objects(), variable_targets, variables, error);
        require_with_context(variables_captured, error);
        const auto scalar_json = [](const ScalarVariableValue& value) -> Json {
            switch (value.type) {
            case ScalarVariableType::integer:
                return value.integer;
            case ScalarVariableType::floating:
                return value.floating;
            case ScalarVariableType::string:
                return value.string;
            }
            throw std::runtime_error(error_with_context("Invalid checkpoint variable type"));
        };
        for (size_t i = 0; i < input.variables.size(); ++i) {
            const auto& row = input.variables[i];
            const auto& values = row.values;
            ERRARE("[server/checkpoints] variable={} owner={} name='{}'", i, row.owner, std::string_view(values.expected.name));
            require_with_context(variables[i].expected_present == (published ? values.desired_present : values.expected_present)
                    && variables[i].expected == (published ? values.desired : values.expected),
                "Workspace checkpoint variable differs from operation expectation");
            const auto& object = objects[row.owner];
            const bool module = owners[row.owner].type == ObjectType::module;
            auto& parent = module ? *object.value : object.value->at("components");
            auto& locals = state.field(parent, "locals", object.document, object.depth + (module ? 1 : 2));
            if (locals.is_null()) { replace(locals, Json::object(), state.events); }
            require_with_context(locals.is_object(), "Workspace locals source is not an object");
            const auto& name = values.expected.name;
            const auto key = values.expected.type == ScalarVariableType::integer ? "integer"
                : values.expected.type == ScalarVariableType::floating           ? "float"
                                                                                 : "string";
            auto named = locals.find(name);
            require_with_context(named == locals.end() || named->is_object(), "Workspace variable source is not an object");
            const bool present = named != locals.end() && named->contains(key);
            require_with_context(present == values.expected_present
                    && (!present || named->at(key) == scalar_json(values.expected)),
                "Workspace source variable differs from operation expectation");
            if (values.desired_present) {
                if (named == locals.end()) {
                    charge_events(state.events, 3); // Name key and empty object framing.
                    named = locals.emplace(name, Json::object()).first;
                }
                auto encoded = scalar_json(values.desired);
                auto field = named->find(key);
                if (field == named->end()) {
                    charge_events(state.events, 1 + json_events(encoded));
                    (*named)[key] = std::move(encoded);
                } else {
                    replace(*field, std::move(encoded), state.events);
                }
            } else if (present) {
                charge_events(state.events, 0, 1 + json_events(named->at(key)));
                named->erase(key);
                if (named->empty()) {
                    charge_events(state.events, 0, 3);
                    locals.erase(named);
                }
            }
        }
        if (!input.memberships.empty()) {
            const bool container_mode = input.memberships.front().collection >= WorkspaceCollection::inventory
                && input.memberships.front().collection <= WorkspaceCollection::store_weapons;
            if (container_mode) {
                const bool removing = input.memberships.front().before_attached;
                constexpr std::array store_names{"armor", "miscellaneous", "potions", "rings", "weapons"};
                // Group rows by owner index.
                std::vector<uint32_t> touched_owners;
                for (const auto& row : input.memberships) {
                    require_with_context(row.before_attached == removing, "Mixed container membership directions");
                    if (std::ranges::find(touched_owners, row.owner) == touched_owners.end()) {
                        touched_owners.push_back(row.owner);
                    }
                }
                std::vector<uint32_t> structural_docs;
                std::vector<size_t> container_field_indices;
                for (const auto owner_idx : touched_owners) {
                    const auto& owner = objects[owner_idx];
                    auto& document = sources.documents_[owner.document];
                    const bool blueprint = document.graph.profile == SerializationProfile::blueprint;
                    auto& components = owner.value->at("components");
                    require_with_context(components.is_object(), "Container membership owner has no components object");

                    bool has_inv = false, has_eq = false, has_store = false;
                    for (const auto& row : input.memberships) {
                        if (row.owner != owner_idx) { continue; }
                        if (row.collection == WorkspaceCollection::inventory) {
                            has_inv = true;
                        } else if (row.collection == WorkspaceCollection::equipment) {
                            has_eq = true;
                        } else {
                            has_store = true;
                        }
                    }
                    const auto match_entry = [&](const Json& item_val, const WorkspaceMembershipOperation& row) {
                        if (blueprint) {
                            return item_val.is_string() && item_val.get_ref<const std::string&>() == row.ref_resref.view();
                        }
                        return item_val.is_object() && item_val.contains("object") && item_val.at("object").is_object()
                            && item_val.at("object").contains("uuid") && item_val.at("object").at("uuid").is_string()
                            && item_val.at("object").at("uuid").get_ref<const std::string&>() == uuids::to_string(row.uuid);
                    };

                    if (has_inv) {
                        auto& inv_field = state.field(components, "inventory", owner.document, owner.depth + 2);
                        const size_t field_idx = state.fields.size() - 1;
                        if (inv_field.is_null()) { replace(inv_field, Json::array(), state.events); }
                        require_with_context(inv_field.is_array(), "Container checkpoint inventory source is not an array");
                        Json next_inv = inv_field;
                        std::vector<size_t> rows;
                        for (size_t i = 0; i < input.memberships.size(); ++i) {
                            if (input.memberships[i].owner == owner_idx && input.memberships[i].collection == WorkspaceCollection::inventory) {
                                rows.push_back(i);
                            }
                        }
                        if (removing) {
                            for (size_t k = rows.size(); k-- > 0;) {
                                const auto& row = input.memberships[rows[k]];
                                require_with_context(row.index < next_inv.size() && next_inv[row.index].is_object()
                                        && next_inv[row.index].contains("item") && match_entry(next_inv[row.index].at("item"), row)
                                        && next_inv[row.index].at("position") == Json::array({row.x, row.y}),
                                    "Container inventory removal source differs from operation expectation");
                                next_inv.erase(next_inv.begin() + row.index);
                            }
                        } else {
                            for (const auto idx : rows) {
                                const auto& row = input.memberships[idx];
                                require_with_context(row.index <= next_inv.size(), "Container inventory insert index out of range");
                                Json entry = {{"item", blueprint ? Json(std::string{row.ref_resref.view()}) : Json::parse(row.archive)},
                                    {"position", Json::array({row.x, row.y})}};
                                next_inv.insert(next_inv.begin() + row.index, std::move(entry));
                            }
                        }
                        replace(inv_field, std::move(next_inv), state.events);
                        container_field_indices.push_back(field_idx);
                    }
                    if (has_eq) {
                        auto& eq_field = state.field(components, "equipment", owner.document, owner.depth + 2);
                        const size_t field_idx = state.fields.size() - 1;
                        if (eq_field.is_null()) { replace(eq_field, Json::object(), state.events); }
                        require_with_context(eq_field.is_object(), "Container checkpoint equipment source is not an object");
                        Json next_eq = eq_field;
                        for (const auto& row : input.memberships) {
                            if (row.owner != owner_idx || row.collection != WorkspaceCollection::equipment) { continue; }
                            const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(row.equip_slot))};
                            if (removing) {
                                require_with_context(next_eq.contains(slot_name) && match_entry(next_eq.at(slot_name), row),
                                    "Container equipment removal source differs from operation expectation");
                                next_eq.erase(slot_name);
                            } else {
                                require_with_context(!next_eq.contains(slot_name), "Container equipment insert slot is occupied");
                                next_eq[slot_name] = blueprint ? Json(std::string{row.ref_resref.view()}) : Json::parse(row.archive);
                            }
                        }
                        replace(eq_field, std::move(next_eq), state.events);
                        container_field_indices.push_back(field_idx);
                    }
                    if (has_store) {
                        auto& store_field = state.field(components, "store_inventory", owner.document, owner.depth + 2);
                        const size_t field_idx = state.fields.size() - 1;
                        if (store_field.is_null()) {
                            Json empty_store = Json::object();
                            for (const auto* cat : store_names) {
                                empty_store[cat] = Json::array();
                            }
                            empty_store["will_not_buy"] = Json::array();
                            empty_store["will_only_buy"] = Json::array();
                            replace(store_field, std::move(empty_store), state.events);
                        }
                        require_with_context(store_field.is_object(), "Container checkpoint store_inventory source is not an object");
                        Json next_store = store_field;
                        for (size_t c = 0; c < store_names.size(); ++c) {
                            const auto coll = static_cast<WorkspaceCollection>(static_cast<size_t>(WorkspaceCollection::store_armor) + c);
                            std::vector<size_t> rows;
                            for (size_t i = 0; i < input.memberships.size(); ++i) {
                                if (input.memberships[i].owner == owner_idx && input.memberships[i].collection == coll) {
                                    rows.push_back(i);
                                }
                            }
                            if (rows.empty()) { continue; }
                            const auto* cat_name = store_names[c];
                            if (!next_store.contains(cat_name) || next_store.at(cat_name).is_null()) {
                                next_store[cat_name] = Json::array();
                            }
                            auto& arr = next_store.at(cat_name);
                            require_with_context(arr.is_array(), "Container checkpoint store category is not an array");
                            if (removing) {
                                for (size_t k = rows.size(); k-- > 0;) {
                                    const auto& row = input.memberships[rows[k]];
                                    require_with_context(row.index < arr.size() && arr[row.index].is_object()
                                            && arr[row.index].contains("item") && match_entry(arr[row.index].at("item"), row),
                                        "Container store removal source differs from operation expectation");
                                    arr.erase(arr.begin() + row.index);
                                }
                            } else {
                                for (const auto idx : rows) {
                                    const auto& row = input.memberships[idx];
                                    require_with_context(row.index <= arr.size(), "Container store insert index out of range");
                                    Json entry = {{"infinite", row.infinite},
                                        {"item", blueprint ? Json(std::string{row.ref_resref.view()}) : Json::parse(row.archive)},
                                        {"position", Json::array({row.x, row.y})}};
                                    arr.insert(arr.begin() + row.index, std::move(entry));
                                }
                            }
                        }
                        replace(store_field, std::move(next_store), state.events);
                        container_field_indices.push_back(field_idx);
                    }
                    if (!blueprint && std::ranges::find(structural_docs, owner.document) == structural_docs.end()) {
                        structural_docs.push_back(owner.document);
                    }
                }
                if (!structural_docs.empty()) {
                    // Temporarily apply staged container fields (restored on scope exit) so
                    // prepare_workspace_snapshot_graphs computes exact post-edit graph/node pointers & depths.
                    std::vector<size_t> swapped_existing;
                    std::vector<std::pair<size_t, Json::object_t::iterator>> inserted_new;
                    const auto restore_fields = create_scope_exit([&] {
                        for (size_t k = inserted_new.size(); k-- > 0;) {
                            auto& field = state.fields[inserted_new[k].first];
                            field.inserted = field.parent->extract(inserted_new[k].second);
                        }
                        for (size_t k = swapped_existing.size(); k-- > 0;) {
                            auto& field = state.fields[swapped_existing[k]];
                            field.destination->swap(field.replacement);
                        }
                    });
                    for (const auto field_idx : container_field_indices) {
                        auto& field = state.fields[field_idx];
                        if (field.destination) {
                            field.destination->swap(field.replacement);
                            swapped_existing.push_back(field_idx);
                        } else {
                            Json::object_t tmp;
                            tmp.emplace(field.name, std::move(field.replacement));
                            field.inserted = tmp.extract(tmp.begin());
                            auto res = field.parent->insert(std::move(field.inserted));
                            require_with_context(res.inserted, "Container checkpoint duplicate field insertion");
                            inserted_new.emplace_back(field_idx, res.position);
                        }
                    }
                    std::vector<WorkspaceSnapshotGraphSource> graph_sources;
                    std::vector<WorkspaceSnapshotGraph> candidates(structural_docs.size());
                    for (size_t i = 0; i < structural_docs.size(); ++i) {
                        const auto doc_idx = structural_docs[i];
                        const auto& document = sources.documents_[doc_idx];
                        size_t binding_idx = 0;
                        for (size_t o = 0; o < objects.size(); ++o) {
                            if (objects[o].document == doc_idx) {
                                binding_idx = o;
                                break;
                            }
                        }
                        require_with_context(binding_idx < bindings.size(), "Container structural bindings missing");
                        const auto doc_root = document.graph.nodes.front().object;
                        graph_sources.push_back({{doc_root, document.graph.document, SerializationProfile::instance},
                            document.source.get(), {}, bindings[binding_idx].objects});
                    }
                    const bool graphed = prepare_workspace_snapshot_graphs(kernel::objects(), sources.world_, graph_sources, candidates, error);
                    require_with_context(graphed, error);
                    std::vector<WorkspaceSnapshotIdentitySource> identity_sources;
                    std::vector<WorkspaceDocumentIdentities> replacement_identities(structural_docs.size());
                    for (size_t i = 0; i < structural_docs.size(); ++i) {
                        identity_sources.push_back({sources.documents_[structural_docs[i]].path, &candidates[i]});
                    }
                    const bool identified = prepare_workspace_snapshot_identities(kernel::objects(), sources.world_,
                        identity_sources, replacement_identities, error);
                    require_with_context(identified, error);
                    size_t total_nodes = 0;
                    for (const auto& document : sources.documents_) {
                        total_nodes += document.nodes.size();
                    }
                    for (const auto doc_idx : structural_docs) {
                        total_nodes -= sources.documents_[doc_idx].nodes.size();
                    }
                    state.structural.resize(structural_docs.size());
                    for (size_t i = 0; i < structural_docs.size(); ++i) {
                        const auto doc_idx = structural_docs[i];
                        auto& structural = state.structural[i];
                        structural.document = doc_idx;
                        auto& document = sources.documents_[doc_idx];
                        require_with_context(candidates[i].nodes.size() <= workspace_binding_limit - total_nodes,
                            "Container structural checkpoint node budget exceeded");
                        total_nodes += candidates[i].nodes.size();
                        structural.candidate = std::move(candidates[i]);
                        structural.identity = std::move(replacement_identities[i]);
                        const auto destination = std::ranges::find(structural_identities, document.path, &WorkspaceDocumentIdentities::path);
                        require_with_context(destination != structural_identities.end()
                                && destination->root() == document.graph.nodes.front().object
                                && destination->world() == sources.world_
                                && destination->service_generation() == sources.service_generation_,
                            "Container structural checkpoint identity destination changed");
                        structural.destination = &*destination;
                        auto& candidate = structural.candidate;
                        std::vector<uint32_t> address_order(candidate.nodes.size());
                        std::iota(address_order.begin(), address_order.end(), 0u);
                        std::ranges::sort(address_order, std::less<Json*>{}, [&](uint32_t n) { return candidate.nodes[n]; });
                        structural.depths.assign(candidate.nodes.size(), UINT32_MAX);
                        collect_depths(*document.source, 0, candidate.nodes, address_order, structural.depths);
                        require_with_context(std::ranges::find(structural.depths, UINT32_MAX) == structural.depths.end(),
                            "Container structural checkpoint node has no JSON depth");
                        structural.live_order.resize(candidate.nodes.size());
                        std::iota(structural.live_order.begin(), structural.live_order.end(), 0u);
                        std::ranges::sort(structural.live_order, {}, [&](uint32_t n) { return candidate.graph.nodes[n].object.to_ull(); });
                    }
                    // For newly inserted fields, restore replacement from extracted node handle so
                    // the final measurement loop below handles them uniformly!
                    for (const auto& [field_idx, _] : inserted_new) {
                        // restore_fields will run right after this block; handle below after scope_exit.
                        (void)field_idx;
                    }
                }
                for (const auto field_idx : container_field_indices) {
                    auto& field = state.fields[field_idx];
                    if (!field.destination && !field.inserted.empty()) {
                        field.replacement = std::move(field.inserted.mapped());
                        field.inserted = {};
                    }
                }
            } else {
                constexpr std::array names{"creatures", "doors", "encounters", "items", "placeables", "sounds", "stores", "triggers", "waypoints"};
                std::vector<WorkspaceMembershipCollectionSource> collections;
                for (const auto& row : input.memberships) {
                    if (!collections.empty() && collections.back().owner == row.owner && collections.back().collection == row.collection) { continue; }
                    const auto name = names[size_t(row.collection) - size_t(WorkspaceCollection::creatures)];
                    collections.push_back({row.owner, row.collection, &objects[row.owner].value->at(name)});
                }
                std::vector<WorkspaceMembershipCollectionUpdate> updates;
                const bool updated = prepare_workspace_membership_collections(input, collections, updates, error);
                require_with_context(updated, error);
                state.fields.reserve(state.fields.size() + updates.size());
                std::vector<std::vector<WorkspaceSnapshotCollection>> replacements(objects.size());
                for (auto& update : updates) {
                    const auto& object = objects[update.owner];
                    const auto name = names[size_t(update.collection) - size_t(WorkspaceCollection::creatures)];
                    State::Field field;
                    field.parent = &object.value->get_ref<Json::object_t&>();
                    field.destination = &object.value->at(name);
                    field.name = name;
                    field.document = object.document;
                    field.depth = 1;
                    field.before = update.before;
                    field.replacement = std::move(update.values);
                    charge_events(state.events, update.after.events, update.before.events);
                    state.fields.push_back(std::move(field));
                    state.metrics[object.document].touched = true;
                    replacements[update.owner].push_back({update.collection, &state.fields.back().replacement});
                }
                std::vector<WorkspaceSnapshotGraphSource> graph_sources;
                std::vector<WorkspaceSnapshotGraph> candidates(objects.size());
                for (size_t i = 0; i < objects.size(); ++i) {
                    const auto& document = sources.documents_[objects[i].document];
                    graph_sources.push_back({{owners[i], document.graph.document, SerializationProfile::instance},
                        objects[i].value, replacements[i], bindings[i].objects});
                }
                const bool graphed = prepare_workspace_snapshot_graphs(kernel::objects(), sources.world_, graph_sources, candidates, error);
                require_with_context(graphed, error);
                std::vector<WorkspaceSnapshotIdentitySource> identity_sources;
                std::vector<WorkspaceDocumentIdentities> replacement_identities(objects.size());
                for (size_t i = 0; i < objects.size(); ++i) {
                    identity_sources.push_back({input.owners[i].path, &candidates[i]});
                }
                const bool identified = prepare_workspace_snapshot_identities(kernel::objects(), sources.world_,
                    identity_sources, replacement_identities, error);
                require_with_context(identified, error);
                size_t total_nodes = 0;
                for (const auto& document : sources.documents_) {
                    total_nodes += document.nodes.size();
                }
                for (const auto& object : objects) {
                    total_nodes -= sources.documents_[object.document].nodes.size();
                }
                state.structural.resize(objects.size());
                for (size_t i = 0; i < objects.size(); ++i) {
                    auto& structural = state.structural[i];
                    structural.document = objects[i].document;
                    auto& document = sources.documents_[structural.document];
                    require_with_context(candidates[i].nodes.size() <= workspace_binding_limit - total_nodes,
                        "Structural checkpoint node budget exceeded");
                    total_nodes += candidates[i].nodes.size();
                    structural.candidate = std::move(candidates[i]);
                    structural.identity = std::move(replacement_identities[i]);
                    const auto destination = std::ranges::find(structural_identities, document.path, &WorkspaceDocumentIdentities::path);
                    require_with_context(destination != structural_identities.end() && destination->root() == owners[i]
                            && destination->world() == sources.world_ && destination->service_generation() == sources.service_generation_,
                        "Structural checkpoint identity destination changed");
                    structural.destination = &*destination;
                    auto& candidate = structural.candidate;
                    std::vector<uint32_t> address_order(candidate.nodes.size());
                    std::iota(address_order.begin(), address_order.end(), 0u);
                    std::ranges::sort(address_order, std::less<Json*>{}, [&](uint32_t n) { return candidate.nodes[n]; });
                    structural.depths.assign(candidate.nodes.size(), UINT32_MAX);
                    collect_depths(*document.source, 0, candidate.nodes, address_order, structural.depths);
                    for (const auto& replacement : replacements[i]) {
                        collect_depths(*replacement.values, 1, candidate.nodes, address_order, structural.depths);
                    }
                    require_with_context(std::ranges::find(structural.depths, UINT32_MAX) == structural.depths.end(),
                        "Structural checkpoint node has no JSON depth");
                    structural.live_order.resize(candidate.nodes.size());
                    std::iota(structural.live_order.begin(), structural.live_order.end(), 0u);
                    std::ranges::sort(structural.live_order, {}, [&](uint32_t n) { return candidate.graph.nodes[n].object.to_ull(); });
                }
            }
        }
        // Replace disjoint semantic fields. Parent empty-object framing is charged
        // only once when several missing final members share the same parent.
        std::vector<Json::object_t*> opened;
        for (auto& field : state.fields) {
            ERRARE("[server/checkpoints] measure field '{}' document={} depth={}", std::string_view{field.name}, field.document, field.depth);
            auto after = measure(field.replacement, field.depth);
            auto& document = state.metrics[field.document];
            require_with_context(field.before.bytes <= document.bytes && field.before.events <= document.events,
                "Workspace checkpoint field exceeds document metrics");
            if (!field.destination) {
                const auto key = measure(Json(field.name), 0);
                const auto parent_depth = field.depth - 1;
                after.bytes += key.bytes + 4 * field.depth + 4;
                if (field.parent->empty() && std::ranges::find(opened, field.parent) == opened.end()) {
                    after.bytes += 4 * parent_depth;
                    opened.push_back(field.parent);
                }
                ++after.events; // Object key.
                Json::object_t insertion;
                insertion.emplace(field.name, std::move(field.replacement));
                field.inserted = insertion.extract(insertion.begin());
            }
            require_with_context(after.bytes <= measure_limit - (document.bytes - field.before.bytes),
                "Workspace checkpoint encoded measurement exceeds limit");
            document.bytes = document.bytes - field.before.bytes + after.bytes;
            document.events = document.events - field.before.events + after.events;
        }
        size_t reserved = 0, events = 0;
        for (size_t i = 0; i < state.metrics.size(); ++i) {
            const auto& document = sources.documents_[i];
            const auto& metrics = state.metrics[i];
            require_with_context(!metrics.touched || document.edited != UINT64_MAX,
                "Workspace checkpoint document edit generation exhausted");
            require_with_context(metrics.events <= catalog_area_json_events_limit - events, "Workspace checkpoint JSON structural budget exceeded");
            events += metrics.events;
            const auto reservation = std::max(document.raw_bytes, metrics.bytes);
            if (!published) {
                require_with_context(reservation <= workspace_document_limit && reservation <= workspace_commit_limit - reserved,
                    "Workspace checkpoint encoded reservation exceeds document/aggregate limit");
                reserved += reservation;
                if (metrics.touched) { state.documents.push_back({document.path, document.digest, reservation}); }
            }
        }
        require_with_context(events == state.events, "Workspace checkpoint JSON metrics disagree");
        state.ready = true;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_workspace_checkpoint_updates(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources, PreparedWorkspaceCheckpointUpdates& output, std::string& error)
{
    return PreparedWorkspaceCheckpointUpdates::prepare(runtime, strings, identities, input, sources, false, output, error);
}

bool prepare_workspace_membership_checkpoints(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    std::span<const WorkspaceMembershipCheckpointBindings> bindings, WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointUpdates& output, std::string& error)
{
    if (input.memberships.empty()) {
        error = "Membership checkpoint preparation requires membership rows";
        return false;
    }
    return PreparedWorkspaceCheckpointUpdates::prepare(runtime, strings, identities, input, sources, false,
        output, error, identities, bindings);
}

bool publish_workspace_checkpoint_updates(WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointUpdates&& prepared) noexcept
{
    // Raw map-node insertion relies on this repository's concrete JSON storage.
    // It bypasses the optional parent-pointer bookkeeping of JSON diagnostics.
    static_assert(JSON_DIAGNOSTICS == 0);
    static_assert(std::is_same_v<Json::object_t::allocator_type,
        std::allocator<std::pair<const Json::string_t, Json>>>);
    static_assert(std::is_same_v<Json::object_t::key_compare, std::less<>>);
    static_assert(noexcept(std::declval<Json&>().swap(std::declval<Json&>())));
    static_assert(noexcept(std::declval<const Json::string_t&>() < std::declval<const Json::string_t&>()));
    if (!prepared.ready()) { return false; }
    auto& state = *prepared.state_;
    if (!sources.ready_ || state.owner != &sources || state.generation != sources.generation_
        || state.service_generation != kernel::services().generation()
        || state.runtime != &kernel::runtime() || state.strings != &kernel::strings()
        || state.runtime_generation != kernel::runtime().propset_generation()
        || !kernel::config().profile() || state.profile != *kernel::config().profile()
        || state.metrics.size() != sources.documents_.size()) {
        return false;
    }
    // Epochs are checked before dereferencing any borrowed DOM address. These
    // bounded map lookups do not allocate; no source writes precede all guards.
    for (const auto& field : state.fields) {
        const auto found = field.parent->find(field.name);
        if (field.destination) {
            if (found == field.parent->end() || &found->second != field.destination) { return false; }
        } else if (found != field.parent->end() || field.inserted.empty()) {
            return false;
        }
    }
    for (const auto& structural : state.structural) {
        if (structural.document >= sources.documents_.size()) { return false; }
        if (structural.destination
            && (structural.destination->root() != structural.identity.root()
                || structural.destination->world() != sources.world_
                || structural.destination->service_generation() != sources.service_generation_
                || structural.destination->path() != structural.identity.path())) { return false; }
        for (const auto& row : structural.candidate.graph.nodes) {
            if (!kernel::objects().valid(row.object)) { return false; }
        }
    }
    state.ready = false;
    for (auto& field : state.fields) {
        if (field.destination) {
            field.destination->swap(field.replacement);
        } else {
            // Equal standard allocators reuse the detached node. The concrete
            // string comparator cannot throw; absence was checked above.
            auto inserted = field.parent->insert(std::move(field.inserted));
            if (!inserted.inserted) { std::terminate(); }
        }
    }
    for (auto& structural : state.structural) {
        auto& document = sources.documents_[structural.document];
        document.graph = std::move(structural.candidate.graph);
        document.nodes = std::move(structural.candidate.nodes);
        document.depths = std::move(structural.depths);
        document.live_order = std::move(structural.live_order);
        if (structural.destination) { *structural.destination = std::move(structural.identity); }
    }
    for (size_t i = 0; i < state.metrics.size(); ++i) {
        sources.documents_[i].encoded_bytes = state.metrics[i].bytes;
        sources.documents_[i].events = state.metrics[i].events;
        sources.documents_[i].touched |= state.metrics[i].touched;
        if (state.metrics[i].touched) { ++sources.documents_[i].edited; }
    }
    sources.events_ = state.events;
    ++sources.generation_;
    return true;
}

bool overlay_workspace_operations(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const WorkspaceDocumentIdentities> identities, const WorkspaceObjectOperations& input,
    WorkspaceCheckpointSources& sources, std::string& error)
{
    PreparedWorkspaceCheckpointUpdates prepared;
    if (PreparedWorkspaceCheckpointUpdates::prepare(runtime, strings, identities, input, sources, true, prepared, error)
        && publish_workspace_checkpoint_updates(sources, std::move(prepared))) {
        return true;
    }
    // An accepted recovery record has already changed native fields. Failure
    // fences the whole cold staging/world; it must not be reused or advertised.
    sources.ready_ = false;
    if (sources.generation_) { ++sources.generation_; }
    if (error.empty()) { error = error_with_context("Workspace checkpoint recovery publication is stale"); }
    return false;
}

bool encode_workspace_checkpoint_sources(std::span<const WorkspaceDirtyDocument> dirty,
    const WorkspaceCheckpointSources& sources, std::vector<WorkspaceChange>& output, std::string& error)
{
    ERRARE("[server/checkpoints] encode documents={}", dirty.size());
    error.clear();
    try {
        const auto touched = static_cast<size_t>(std::ranges::count(sources.documents_, true, &WorkspaceCheckpointSources::Document::touched));
        require_with_context(sources.ready_ && dirty.size() == touched,
            "Workspace checkpoint dirty set differs from staging");
        std::vector<WorkspaceChange> staged;
        size_t bytes = 0, reserved = 0;
        for (const auto& row : dirty) {
            ERRARE("[server/checkpoints] encode path='{}' reserved={}", std::string_view{row.path}, row.checkpoint_bytes);
            require_with_context(row.checkpoint_bytes > 0 && row.checkpoint_bytes <= workspace_document_limit
                    && row.checkpoint_bytes <= workspace_commit_limit - reserved,
                "Workspace checkpoint reservation limit exceeded");
            reserved += row.checkpoint_bytes;
            const auto found = std::ranges::find(sources.documents_, row.path, &WorkspaceCheckpointSources::Document::path);
            require_with_context(found != sources.documents_.end() && found->digest == row.base_digest && found->touched
                    && std::ranges::find(staged, row.path, &WorkspaceChange::path) == staged.end(),
                "Workspace checkpoint dirty path/digest/touched set mismatch");
            auto encoded = detail::encode_workspace_json(*found->source, std::min<size_t>(row.checkpoint_bytes, workspace_commit_limit - bytes));
            bytes += encoded.size();
            staged.push_back({row.path, row.base_digest, std::move(encoded)});
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedWorkspaceCheckpointBatch::PreparedWorkspaceCheckpointBatch(PreparedWorkspaceCheckpointBatch&& other) noexcept
{
    *this = std::move(other);
}

PreparedWorkspaceCheckpointBatch& PreparedWorkspaceCheckpointBatch::operator=(PreparedWorkspaceCheckpointBatch&& other) noexcept
{
    if (this != &other) {
        owner_ = std::exchange(other.owner_, nullptr);
        baseline_generation_ = other.baseline_generation_;
        service_generation_ = other.service_generation_;
        runtime_generation_ = other.runtime_generation_;
        documents_ = std::move(other.documents_);
    }
    return *this;
}

bool prepare_workspace_checkpoint_batch(std::span<const WorkspaceDirtyDocument> dirty,
    WorkspaceCheckpointSources& sources, std::vector<WorkspaceChange>& output,
    PreparedWorkspaceCheckpointBatch& prepared, std::string& error)
{
    ERRARE("[server/checkpoints] freeze documents={}", dirty.size());
    error.clear();
    try {
        require_with_context(sources.ready_ && sources.service_generation_ == kernel::services().generation()
                && sources.runtime_generation_ == runtime_generation(kernel::runtime()),
            "Workspace checkpoint freeze staging/runtime is stale");
        require_with_context(sources.generation_ && sources.generation_ != UINT64_MAX
                && sources.baseline_generation_ && sources.baseline_generation_ != UINT64_MAX,
            "Workspace checkpoint source generation exhausted");
        std::vector<WorkspaceChange> encoded;
        const bool success = encode_workspace_checkpoint_sources(dirty, sources, encoded, error);
        require_with_context(success, error);
        PreparedWorkspaceCheckpointBatch staged;
        staged.documents_.reserve(encoded.size());
        std::array<size_t, workspace_file_limit> indices{};
        bool raises_floor = false;
        for (size_t i = 0; i < encoded.size(); ++i) {
            const auto& change = encoded[i];
            const auto found = std::ranges::find(sources.documents_, change.path, &WorkspaceCheckpointSources::Document::path);
            indices[i] = static_cast<size_t>(found - sources.documents_.begin());
            require_with_context(!found->graph.nodes.empty(), "Workspace checkpoint freeze graph is empty");
            staged.documents_.push_back({change.path, change.expected_digest, detail::workspace_digest(change.bytes),
                found->graph.nodes.front().object, found->edited, change.bytes.size()});
            raises_floor |= change.bytes.size() > found->raw_bytes;
        }
        if (!encoded.empty()) {
            staged.owner_ = &sources;
            staged.baseline_generation_ = sources.baseline_generation_;
            staged.service_generation_ = sources.service_generation_;
            staged.runtime_generation_ = sources.runtime_generation_;
        }
        // Frozen bytes equal current encoded bytes, so raising the raw floor to
        // that size cannot increase the already checked max(raw, encoded) sum.
        // Preserve it through later edits until the pending cut is published.
        for (size_t i = 0; i < encoded.size(); ++i) {
            auto& document = sources.documents_[indices[i]];
            document.raw_bytes = std::max(document.raw_bytes, encoded[i].bytes.size());
        }
        if (raises_floor) { ++sources.generation_; }
        output = std::move(encoded);
        prepared = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_workspace_checkpoint_batch(WorkspaceCheckpointSources& sources,
    PreparedWorkspaceCheckpointBatch&& prepared) noexcept
{
    if (!prepared.ready() || prepared.owner_ != &sources || !sources.ready_
        || sources.baseline_generation_ != prepared.baseline_generation_
        || !sources.baseline_generation_ || sources.baseline_generation_ == UINT64_MAX
        || !sources.generation_ || sources.generation_ == UINT64_MAX
        || prepared.service_generation_ != kernel::services().generation()
        || prepared.runtime_generation_ != kernel::runtime().propset_generation()) {
        return false;
    }
    std::array<size_t, workspace_file_limit> indices{};
    for (size_t i = 0; i < prepared.documents_.size(); ++i) {
        const auto& row = prepared.documents_[i];
        const auto found = std::ranges::find(sources.documents_, row.path, &WorkspaceCheckpointSources::Document::path);
        // Only clean rows may be removed, and adoption cannot replace a path or
        // share any graph handle. A frozen touched graph therefore stays exact
        // across unrelated adoption/removal, without copying its nodes here.
        if (found == sources.documents_.end() || found->digest != row.before || !found->touched
            || found->graph.nodes.empty() || found->graph.nodes.front().object != row.root
            || found->edited < row.edited || found->raw_bytes < row.bytes) {
            return false;
        }
        indices[i] = static_cast<size_t>(found - sources.documents_.begin());
    }
    for (size_t i = 0; i < prepared.documents_.size(); ++i) {
        auto& row = prepared.documents_[i];
        auto& document = sources.documents_[indices[i]];
        document.digest.swap(row.after);
        document.raw_bytes = row.bytes;
        document.touched = document.edited != row.edited;
    }
    ++sources.generation_;
    ++sources.baseline_generation_;
    prepared.owner_ = nullptr;
    return true;
}

bool capture_workspace_blueprint_sources(ObjectManager& objects, uint64_t world,
    const WorkspaceCheckpointSources& sources, std::span<const ObjectHandle> input,
    std::vector<WorkspaceBlueprintArchive>& output, std::string& error)
{
    ERRARE("[server/checkpoints] capture blueprint sources world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && sources.ready_ && sources.world_ == world
                && sources.service_generation_ == kernel::services().generation()
                && sources.runtime_generation_ == runtime_generation(kernel::runtime()),
            "Blueprint capture requires current checkpoint sources");
        require_with_context(input.size() <= 4, "Blueprint capture exceeds four roots");
        std::vector<WorkspaceBlueprintArchive> staged;
        staged.reserve(input.size());
        size_t bytes = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto object = input[i];
            ERRARE("[server/checkpoints] blueprint row={} object={}", i, object.to_ull());
            require_with_context(objects.valid(object), "Blueprint capture handle is stale");
            require_with_context(std::find(input.begin(), input.begin() + i, object) == input.begin() + i,
                "Duplicate blueprint capture root");
            const auto document = std::ranges::find_if(sources.documents_, [&](const auto& row) {
                return !row.graph.nodes.empty() && row.graph.nodes.front().object == object;
            });
            require_with_context(document != sources.documents_.end()
                    && document->graph.profile == SerializationProfile::blueprint,
                "Blueprint capture target is not a standalone authored root");
            ERRARE("[server/checkpoints] blueprint path='{}' remaining_bytes={}", std::string_view{document->path}, workspace_operation_limit - bytes);
            const detail::WorkspaceJsonMeasure request{document->source.get(), 0};
            detail::WorkspaceJsonMetrics measured;
            const bool valid = detail::measure_workspace_json({&request, 1}, {&measured, 1}, error,
                workspace_operation_limit - bytes);
            require_with_context(valid, error);
            auto encoded = document->source->dump(4);
            require_with_context(encoded.size() == measured.bytes, "Blueprint capture size changed");
            bytes += encoded.size();
            staged.push_back({object, document->path, std::move(encoded)});
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_area_members(ObjectManager& objects, uint64_t world,
    const WorkspaceCheckpointSources& sources, std::span<const ObjectHandle> input,
    std::vector<WorkspaceAreaMemberArchive>& output, std::string& error)
{
    ERRARE("[server/checkpoints] archive area members world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && sources.ready_ && sources.world_ == world
                && sources.service_generation_ == kernel::services().generation()
                && sources.runtime_generation_ == runtime_generation(kernel::runtime()),
            "Area member archive requires current checkpoint sources");
        require_with_context(input.size() <= workspace_identity_requests_limit,
            "Area member archive exceeds 128 roots");
        std::vector<ObjectHandle> unique(input.begin(), input.end());
        std::sort(unique.begin(), unique.end());
        require_with_context(std::adjacent_find(unique.begin(), unique.end()) == unique.end(),
            "Duplicate area member archive request");
        std::vector<WorkspaceAreaMemberArchive> staged;
        staged.reserve(input.size());
        size_t bytes = 0;
        for (const auto object : input) {
            ERRARE("[server/checkpoints] archive child={}", object.to_ull());
            require_with_context(objects.valid(object), "Area member archive handle is stale");
            bool found = false;
            for (const auto& document : sources.documents_) {
                const auto& nodes = document.graph.nodes;
                const auto it = std::ranges::lower_bound(document.live_order, object.to_ull(), {},
                    [&](uint32_t i) { return nodes[i].object.to_ull(); });
                if (it == document.live_order.end() || nodes[*it].object != object) { continue; }
                const auto index = *it;
                const auto& node = nodes[index];
                require_with_context(index && node.parent == 0 && !node.reference
                        && nodes.front().object.type == ObjectType::area
                        && objects.valid(nodes.front().object)
                        && node.collection >= WorkspaceCollection::creatures
                        && node.collection <= WorkspaceCollection::waypoints,
                    "Archive target is not a direct authored Area member");
                const auto& value = *document.nodes[index];
                const auto& uuid_value = value.at("object").at("uuid");
                require_with_context(uuid_value.is_string(), "Area member archive UUID is missing");
                const auto uuid = uuids::uuid::from_string(uuid_value.get_ref<const std::string&>());
                const auto* native = objects.get<ObjectBase>(object);
                require_with_context(uuid && !uuid->is_nil() && native && native->uuid == *uuid,
                    "Area member archive UUID changed");
                const detail::WorkspaceJsonMeasure request{&value, 0};
                detail::WorkspaceJsonMetrics measured;
                const bool valid = detail::measure_workspace_json({&request, 1}, {&measured, 1}, error,
                    workspace_operation_limit - bytes);
                require_with_context(valid, error);
                auto encoded = value.dump(4);
                require_with_context(encoded.size() == measured.bytes, "Area member archive size changed");
                bytes += encoded.size();
                const auto* area = objects.get<Area>(nodes.front().object);
                const auto collection = area_membership_index(object.type);
                require_with_context(area && collection < area_membership_types.size(), "Area member collection is unavailable");
                staged.push_back({object, nodes.front().object, {document.path, *uuid, object.type}, node.collection, node.index,
                    std::move(encoded), area->membership_revisions[collection]});
                found = true;
                break;
            }
            require_with_context(found, "Area member is absent from checkpoint sources");
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_workspace_container_item_archives(ObjectManager& objects, uint64_t world,
    const WorkspaceCheckpointSources& sources, std::span<const ObjectHandle> input,
    std::vector<std::string>& output, std::string& error)
{
    ERRARE("[server/checkpoints] archive container items world={} count={}", world, input.size());
    error.clear();
    try {
        require_with_context(world && sources.ready_ && sources.world_ == world
                && sources.service_generation_ == kernel::services().generation()
                && sources.runtime_generation_ == runtime_generation(kernel::runtime()),
            "Container item archive requires current checkpoint sources");
        require_with_context(input.size() <= workspace_identity_requests_limit,
            "Container item archive exceeds 128 items");
        std::vector<std::string> staged;
        staged.reserve(input.size());
        size_t bytes = 0;
        for (const auto object : input) {
            require_with_context(object.type == ObjectType::item && objects.valid(object),
                "Container item archive handle is stale");
            bool found = false;
            for (const auto& document : sources.documents_) {
                if (document.graph.profile != SerializationProfile::instance) { continue; }
                const auto& nodes = document.graph.nodes;
                const auto it = std::ranges::lower_bound(document.live_order, object.to_ull(), {},
                    [&](uint32_t i) { return nodes[i].object.to_ull(); });
                if (it == document.live_order.end() || nodes[*it].object != object) { continue; }
                const auto index = *it;
                const auto& node = nodes[index];
                require_with_context(index && !node.reference
                        && node.collection >= WorkspaceCollection::inventory
                        && node.collection <= WorkspaceCollection::store_weapons,
                    "Archive target is not an authored container item");
                const auto& value = *document.nodes[index];
                auto encoded = detail::encode_workspace_json(value, workspace_operation_limit - bytes);
                bytes += encoded.size();
                staged.push_back(std::move(encoded));
                found = true;
                break;
            }
            require_with_context(found, "Container item is not in adopted checkpoint sources");
        }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server

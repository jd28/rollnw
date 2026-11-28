#include "workbench_object_preview.hpp"

#include <nw/smalls/profile_previews.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array setup_columns{
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer, 10},
    PreviewRecordColumn{DataValueType::resref, 3}, PreviewRecordColumn{DataValueType::floating},
    PreviewRecordColumn{DataValueType::floating}, PreviewRecordColumn{DataValueType::floating},
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::boolean}};
constexpr std::array model_columns{
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer, 10}};
constexpr std::array light_columns{
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::floating},
    PreviewRecordColumn{DataValueType::floating}, PreviewRecordColumn{DataValueType::floating}};
const std::array<PreviewRecordShape, 3> shapes{{{setup_columns}, {model_columns}, {light_columns}}};
template <size_t Count>
constexpr auto indexed_columns(const std::array<PreviewRecordColumn, Count>& columns)
{
    std::array<PreviewRecordColumn, Count + 1> result{};
    std::copy(columns.begin(), columns.end(), result.begin());
    result.back() = {DataValueType::integer};
    return result;
}
constexpr auto gallery_setup_columns = indexed_columns(setup_columns);
constexpr auto gallery_model_columns = indexed_columns(model_columns);
constexpr auto gallery_light_columns = indexed_columns(light_columns);
constexpr std::array entry_columns{
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::boolean},
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::string},
    PreviewRecordColumn{DataValueType::object}};
const std::array<PreviewRecordShape, 4> gallery_shapes{{{gallery_setup_columns}, {gallery_model_columns}, {gallery_light_columns}, {entry_columns}}};
constexpr size_t owners_limit = smalls::record_snapshot_batch_limit / 3;
constexpr size_t rows_limit = 16384; // Shared native visual read / renderer row boundary.

Resref resource(std::string_view name, bool empty = false)
{
    ERRARE("[client/object-preview] resource '{}' bytes {} allow empty {}", name.substr(0, Resref::maximum_size), name.size(), empty);
    require_with_context((empty || !name.empty()) && name.size() <= Resref::maximum_size && name.find('\0') == name.npos,
        "Object preview resource is empty, oversized or contains NUL");
    try {
        (void)nlohmann::json(name).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
    return Resref{name};
}
void colors(std::span<const int32_t> values, PltColors& output)
{
    require_with_context(values.size() == output.data.size(), "Object preview requires ten palette channels");
    for (size_t i = 0; i < values.size(); ++i) {
        ERRARE("[client/object-preview] palette channel {} value {}", i, values[i]);
        require_with_context(values[i] >= 0 && values[i] <= 255, "Object preview palette value is outside byte range");
        output.data[i] = uint8_t(values[i]);
    }
}
void decode_setup(const InformationRecordPage& page, const PreviewRecordSource& source,
    uint32_t count, uint32_t row, WorkbenchObjectPreview& object)
{
    const auto& c = source.columns;
    auto& visual = object.visual;
    object.available = page.booleans[c[0] * count + row] != 0;
    visual.appearance = page.integers[c[1] * count + row];
    visual.body_variant = page.integers[c[2] * count + row];
    visual.hold_animation = resource(page.strings[c[3] * count + row], true);
    visual.base_plt_color_mask = uint32_t(page.integers[c[4] * count + row]);
    colors(std::span{page.integers}.subspan(c[5] * count + row * 10, 10), visual.base_plt_colors);
    bool ended = false;
    for (size_t j = 0; j < 3; ++j) {
        const auto& name = page.strings[c[6] * count + row * 3 + j];
        if (name.empty()) {
            ended = true;
        } else {
            require_with_context(!ended, "Object preview rig candidates contain a gap");
            (void)resource(name);
            object.display.models.push_back(name);
        }
    }
    object.display.wing_tail_scale = page.reals[c[7] * count + row];
    object.display.helmet_scale = page.reals[c[8] * count + row];
    object.display.hand_item_scale = page.reals[c[9] * count + row];
    object.display.humanoid = page.booleans[c[10] * count + row] != 0;
    object.display.hand_item_visible = page.booleans[c[11] * count + row] != 0;
}

ObjectVisualModel decode_model(const InformationRecordPage& page, const PreviewRecordSource& source,
    uint32_t count, uint32_t row)
{
    const auto& c = source.columns;
    const auto number = [&](size_t col) { return page.integers[c[col] * count + row]; };
    const auto str = [&](size_t col) -> const std::string& { return page.strings[c[col] * count + row]; };
    ObjectVisualModel model{
        .model = resource(str(0)), .plt_texture = resource(str(1), true), .attach_to = resource(str(2), true), .attach_from = resource(str(3), true), .kind = number(4), .slot = number(5), .part = number(6), .source_part = number(7), .model_part = number(8), .flags = uint32_t(number(9)), .plt_color_mask = uint32_t(number(10))};
    colors(std::span{page.integers}.subspan(c[11] * count + row * 10, 10), model.plt_colors);
    return model;
}

ObjectVisualLight decode_light(const InformationRecordPage& page, const PreviewRecordSource& source,
    uint32_t count, uint32_t row)
{
    const auto& c = source.columns;
    return {.light_offset = {page.reals[c[1] * count + row], page.reals[c[2] * count + row], page.reals[c[3] * count + row]},
        .light_color = page.integers[c[0] * count + row]};
}

void validate_context(const WorkbenchObjectPreviews& input)
{
    require_with_context(input.context.world && input.context.sequence <= INT64_MAX && input.manifest_subscription
            && input.context.subscription > input.manifest_subscription && input.context.subscription <= INT64_MAX
            && input.generation && input.catalogue_generation && input.scope.id != object_invalid
            && input.scope.version != ObjectHandle::max_version
            && (input.scope.type == ObjectType::area || standalone_view_scope(input.scope)),
        "Invalid object preview source context");
}
} // namespace

bool load_object_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error)
{
    return load_preview_record_bindings(runtime, module, "__toolset_object_preview_bindings_v1", shapes, output, error);
}

bool select_workbench_object_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/object-preview] select world {} generation {} owners {}", manifest.world, manifest.generation, owners.size());
    try {
        require_with_context(!owners.empty() && owners.size() <= owners_limit, "Object preview requires 1..5 owners");
        std::array<PreviewRecordSource, 3> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)) { return false; }
        std::vector<InformationRecordSelection> staged;
        staged.reserve(owners.size() * sources.size());
        for (size_t i = 0; i < owners.size(); ++i) {
            ERRARE("[client/object-preview] selection {} owner {}", i, owners[i].to_ull());
            require_with_context(standalone_view_scope(owners[i])
                    && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Invalid or repeated object preview owner");
            for (const auto& source : sources) {
                staged.push_back({owners[i], source.view, uint8_t(smalls::PropsetClient::toolset), {}});
            }
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_workbench_object_previews(const WorkbenchObjectPreviews& input, std::string& error)
{
    ERRARE("[client/object-preview] validate world {} subscription {} sequence {} owners {}",
        input.context.world, input.context.subscription, input.context.sequence, input.objects.size());
    try {
        validate_context(input);
        require_with_context(!input.objects.empty() && input.objects.size() <= smalls::profile_preview_resource_limit, "Object preview requires 1..16 owned objects");
        size_t models = 0, lights = 0;
        for (size_t i = 0; i < input.objects.size(); ++i) {
            const auto& object = input.objects[i];
            const auto& visual = object.visual;
            ERRARE("[client/object-preview] owner {} available {} models {} lights {}", visual.owner.to_ull(), object.available, visual.models.size(), visual.lights.size());
            require_with_context(standalone_view_scope(visual.owner)
                    && std::none_of(input.objects.begin(), input.objects.begin() + i, [&](const auto& prior) { return prior.visual.owner == visual.owner; }),
                "Invalid or repeated object preview owner");
            require_with_context(visual.models.size() <= rows_limit - models && visual.lights.size() <= rows_limit - lights,
                "Object preview exceeds 16384 model/light rows");
            models += visual.models.size();
            lights += visual.lights.size();
            require_with_context(visual.appearance >= -1 && visual.body_variant >= 0 && object_visual_plt_color_mask_valid(visual.base_plt_color_mask),
                "Invalid object preview appearance, body variant or palette mask");
            (void)resource(visual.hold_animation.view(), true);
            const auto& rig = object.display;
            require_with_context(rig.error.empty() && rig.models.size() <= 3, "Invalid object preview rig description");
            const bool creature = object.available && visual.owner.type == ObjectType::creature;
            require_with_context(creature ? visual.appearance >= 0 && rig.valid() : rig.models.empty(), "Missing or unexpected object preview rig");
            for (const auto scale : {rig.wing_tail_scale, rig.helmet_scale, rig.hand_item_scale}) {
                require_with_context(std::isfinite(scale) && scale >= 0, "Object preview scale must be finite and nonnegative");
            }
            for (const auto& model : rig.models) {
                (void)resource(model);
            }
            if (!object.available) {
                require_with_context(visual.appearance == -1 && !visual.body_variant && !visual.base_plt_color_mask
                        && visual.hold_animation.empty() && visual.models.empty() && visual.lights.empty()
                        && std::ranges::all_of(visual.base_plt_colors.data, [](auto c) { return c == 0; }),
                    "Unavailable object preview contains visual state");
            }
            for (size_t j = 0; j < visual.models.size(); ++j) {
                const auto& row = visual.models[j];
                ERRARE("[client/object-preview] model {} '{}' kind {} flags {} mask {}", j, row.model.view(), row.kind, row.flags, row.plt_color_mask);
                (void)resource(row.model.view());
                for (const auto* name : {&row.plt_texture, &row.attach_to, &row.attach_from}) {
                    (void)resource(name->view(), true);
                }
                require_with_context(row.kind >= ObjectVisualModelKind::root && row.kind <= ObjectVisualModelKind::creature_attachment
                        && row.slot >= -1 && row.source_part >= 0 && row.model_part >= 0
                        && object_visual_model_flags_valid(row.flags) && object_visual_plt_color_mask_valid(row.plt_color_mask),
                    "Invalid object preview model metadata");
            }
            for (size_t j = 0; j < visual.lights.size(); ++j) {
                const auto& row = visual.lights[j];
                ERRARE("[client/object-preview] light {} color {} offset ({}, {}, {})", j, row.light_color, row.light_offset.x, row.light_offset.y, row.light_offset.z);
                require_with_context(row.light_color >= 0 && std::isfinite(row.light_offset.x)
                        && std::isfinite(row.light_offset.y) && std::isfinite(row.light_offset.z),
                    "Invalid object preview light");
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_object_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, WorkbenchObjectPreviews& output, std::string& error)
{
    ERRARE("[client/object-preview] receive world {} sequence {} results {}", input.context.world, input.context.sequence, input.results.size());
    try {
        std::array<PreviewRecordSource, 3> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)
            || !validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ObjectHandle> owners;
        for (const auto& choice : request.records) {
            if (choice.view == sources[0].view) { owners.push_back(choice.owner); }
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_object_previews(bindings, manifest, owners, expected, error)) { return false; }
        require_with_context(expected == request.records, "Object preview requires complete ordered setup/model/light roles");
        WorkbenchObjectPreviews staged{input.context, input.scope, input.generation, input.manifest_subscription, input.catalogue_generation, {}};
        staged.objects.resize(owners.size());
        size_t model_count = 0, light_count = 0;
        for (size_t i = 0; i < owners.size(); ++i) {
            ERRARE("[client/object-preview] decode owner {}", owners[i].to_ull());
            auto& object = staged.objects[i];
            auto& visual = object.visual;
            visual.owner = owners[i];
            const auto& setup = input.results[3 * i];
            require_with_context(setup.total == 1, "Object preview setup requires exactly one row");
            decode_setup(setup.pages.front(), sources[0], 1, 0, object);
            const auto& models = input.results[3 * i + 1];
            require_with_context(models.total <= rows_limit - model_count, "Object preview exceeds 16384 model rows");
            model_count += models.total;
            visual.models.reserve(models.total);
            for (size_t p = 0; p < models.pages.size(); ++p) {
                const auto& values = models.pages[p];
                const auto count = std::min(smalls::record_snapshot_page_limit, models.total - uint32_t(p) * smalls::record_snapshot_page_limit);
                for (uint32_t r = 0; r < count; ++r) {
                    ERRARE("[client/object-preview] model page {} row {}", p, r);
                    visual.models.push_back(decode_model(values, sources[1], count, r));
                }
            }
            const auto& lights = input.results[3 * i + 2];
            require_with_context(lights.total <= rows_limit - light_count, "Object preview exceeds 16384 light rows");
            light_count += lights.total;
            visual.lights.reserve(lights.total);
            for (size_t p = 0; p < lights.pages.size(); ++p) {
                const auto& values = lights.pages[p];
                const auto count = std::min(smalls::record_snapshot_page_limit, lights.total - uint32_t(p) * smalls::record_snapshot_page_limit);
                for (uint32_t r = 0; r < count; ++r) {
                    visual.lights.push_back(decode_light(values, sources[2], count, r));
                }
            }
        }
        if (!validate_workbench_object_previews(staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool load_gallery_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error)
{
    return load_preview_record_bindings(runtime, module, "__toolset_gallery_preview_bindings_v1", gallery_shapes, output, error);
}

bool select_workbench_gallery_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, ObjectHandle owner,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/gallery-preview] select world {} generation {} owner {}", manifest.world, manifest.generation, owner.to_ull());
    try {
        require_with_context(standalone_view_scope(owner), "Invalid gallery owner");
        std::array<PreviewRecordSource, 4> sources;
        if (!resolve_preview_record_sources(bindings, manifest, gallery_shapes, sources, error)) { return false; }
        std::vector<InformationRecordSelection> staged;
        for (const auto& source : sources) {
            staged.push_back({owner, source.view, uint8_t(smalls::PropsetClient::toolset), {}});
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_workbench_gallery_previews(const WorkbenchGalleryPreviews& input, std::string& error)
{
    ERRARE("[client/gallery-preview] owner {} total {} prepared {} entries {} children {}", input.owner.to_ull(), input.total,
        input.prepared, input.entries.size(), input.previews.objects.size());
    try {
        validate_context(input.previews);
        require_with_context(standalone_view_scope(input.owner), "Gallery owner is invalid");
        require_with_context(input.entries.size() <= smalls::profile_preview_resource_limit
                && input.entries.size() <= input.total && (input.prepared || input.entries.empty()),
            "Gallery prefix or preparation state is invalid");
        size_t next = 0;
        for (size_t i = 0; i < input.entries.size(); ++i) {
            const auto& entry = input.entries[i];
            ERRARE("[client/gallery-preview] entry {} source '{}' child {} object {}", i, entry.source.view(), entry.child.to_ull(), entry.object);
            if (entry.object == UINT32_MAX) {
                require_with_context(entry.child == ObjectHandle{}, "Unavailable gallery entry has a child identity");
            } else {
                require_with_context(entry.object == next && next < input.previews.objects.size()
                        && entry.child == input.previews.objects[next].visual.owner && entry.child != input.owner,
                    "Gallery child association is invalid");
                ++next;
            }
        }
        require_with_context(next == input.previews.objects.size(), "Gallery contains unassociated children");
        if (next && !validate_workbench_object_previews(input.previews, error)) { return false; }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_gallery_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, WorkbenchGalleryPreviews& output, std::string& error)
{
    ERRARE("[client/gallery-preview] world {} sequence {} results {}", input.context.world, input.context.sequence, input.results.size());
    try {
        std::array<PreviewRecordSource, 4> sources;
        if (!resolve_preview_record_sources(bindings, manifest, gallery_shapes, sources, error)
            || !validate_information_records(manifest, request, input, error)) { return false; }
        require_with_context(request.records.size() == sources.size(), "Gallery requires exactly four record roles");
        const auto owner = request.records.front().owner;
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_gallery_previews(bindings, manifest, owner, expected, error)) { return false; }
        require_with_context(expected == request.records, "Gallery requires complete ordered setup/model/light/entry roles");
        WorkbenchGalleryPreviews staged;
        staged.owner = owner;
        staged.previews = {input.context, input.scope, input.generation, input.manifest_subscription, input.catalogue_generation, {}};
        validate_context(staged.previews);
        const auto& entries = input.results[3];
        require_with_context(entries.total >= 1 && entries.total <= smalls::profile_preview_resource_limit, "Gallery requires 1..16 entry rows or one empty header");
        const auto& page = entries.pages.front();
        const auto& c = sources[3].columns;
        const auto count = entries.total;
        const auto total = page.integers[c[1] * count];
        require_with_context(total >= 0, "Gallery source total is negative");
        staged.total = uint32_t(total);
        staged.prepared = page.booleans[c[3] * count] != 0;
        const bool header = page.integers[c[0] * count] == -1;
        if (header) {
            require_with_context(count == 1 && page.strings[c[2]].empty() && !page.booleans[c[4]]
                    && page.objects[c[6]] == ObjectHandle{},
                "Malformed empty gallery header");
            staged.diagnostic = page.strings[c[5]];
        } else {
            require_with_context(staged.prepared && count <= staged.total, "Unprepared or oversized gallery entry prefix");
            staged.entries.reserve(count);
            staged.previews.objects.reserve(count);
            for (uint32_t r = 0; r < count; ++r) {
                ERRARE("[client/gallery-preview] entry {} total {}", r, count);
                require_with_context(page.integers[c[0] * count + r] == int32_t(r)
                        && page.integers[c[1] * count + r] == total && page.booleans[c[3] * count + r],
                    "Gallery entry order, source total or preparation state differs");
                auto& entry = staged.entries.emplace_back();
                entry.source = resource(page.strings[c[2] * count + r], true);
                entry.diagnostic = page.strings[c[5] * count + r];
                entry.child = page.objects[c[6] * count + r];
                if (page.booleans[c[4] * count + r]) {
                    require_with_context(standalone_view_scope(entry.child)
                            && std::ranges::none_of(staged.previews.objects, [&](const auto& object) { return object.visual.owner == entry.child; }),
                        "Invalid or repeated gallery child identity");
                    entry.object = uint32_t(staged.previews.objects.size());
                    staged.previews.objects.emplace_back().visual.owner = entry.child;
                } else {
                    require_with_context(entry.child == ObjectHandle{}, "Unavailable gallery entry has a child identity");
                }
            }
        }
        require_with_context(input.results[0].total == staged.previews.objects.size(), "Gallery setup count differs from available children");
        require_with_context(input.results[1].total <= rows_limit && input.results[2].total <= rows_limit, "Gallery exceeds model/light row limits");
        std::array<bool, smalls::profile_preview_resource_limit> seen{};
        for (size_t role = 0; role < 3; ++role) {
            const auto& result = input.results[role];
            const auto& source = sources[role];
            const auto entry_column = source.columns[gallery_shapes[role].columns.size() - 1];
            for (size_t p = 0; p < result.pages.size(); ++p) {
                const auto& values = result.pages[p];
                const auto rows = std::min(smalls::record_snapshot_page_limit, result.total - uint32_t(p) * smalls::record_snapshot_page_limit);
                for (uint32_t r = 0; r < rows; ++r) {
                    const auto index = values.integers[entry_column * rows + r];
                    ERRARE("[client/gallery-preview] role {} page {} row {} entry {}", role, p, r, index);
                    require_with_context(index >= 0 && size_t(index) < staged.entries.size(), "Gallery visual entry index is out of range");
                    const auto object_index = staged.entries[size_t(index)].object;
                    require_with_context(object_index < staged.previews.objects.size(), "Gallery visual refers to an unavailable child");
                    auto& object = staged.previews.objects[object_index];
                    if (role == 0) {
                        require_with_context(!seen[object_index], "Repeated gallery setup entry");
                        seen[object_index] = true;
                        decode_setup(values, source, rows, r, object);
                    } else if (role == 1) {
                        object.visual.models.push_back(decode_model(values, source, rows, r));
                    } else {
                        object.visual.lights.push_back(decode_light(values, source, rows, r));
                    }
                }
            }
        }
        if (!validate_workbench_gallery_previews(staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

#include "workbench_item_preview.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array setup_columns{
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::resref, 3}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer, 10}, PreviewRecordColumn{DataValueType::floating},
    PreviewRecordColumn{DataValueType::floating}, PreviewRecordColumn{DataValueType::floating},
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::boolean},
    PreviewRecordColumn{DataValueType::boolean}};
constexpr std::array model_columns{
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer, 10}};
const std::array<PreviewRecordShape, 2> shapes{{{setup_columns, 1}, {model_columns, 1}}};

bool live(ObjectHandle owner)
{
    return owner.id != object_invalid && owner.version != ObjectHandle::max_version && owner.type != ObjectType::invalid;
}
Resref resource(std::string_view name, bool empty = false)
{
    require_with_context((empty || !name.empty()) && name.size() <= Resref::maximum_size && name.find('\0') == name.npos,
        "Item preview resource is empty, oversized or contains NUL");
    (void)nlohmann::json(name).dump();
    return Resref{name};
}
void colors(std::span<const int32_t> input, PltColors& output)
{
    require_with_context(input.size() == output.data.size(), "Item preview palette requires ten channels");
    for (size_t i = 0; i < input.size(); ++i) {
        ERRARE("[client/item-preview] palette channel {} value {}", i, input[i]);
        require_with_context(input[i] >= 0 && input[i] <= 255, "Item preview palette value is outside byte range");
        output.data[i] = uint8_t(input[i]);
    }
}
} // namespace

bool load_item_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error)
{
    return load_preview_record_bindings(runtime, module, "__toolset_item_preview_bindings_v1", shapes, output, error);
}

bool select_workbench_item_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, std::span<const ItemPreviewSelection> selections,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/item-preview] select world {} generation {} owners {}", manifest.world, manifest.generation, selections.size());
    try {
        require_with_context(!selections.empty() && selections.size() <= 8, "Item preview requires 1..8 owners");
        std::array<PreviewRecordSource, 2> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)) { return false; }
        std::vector<InformationRecordSelection> staged;
        staged.reserve(selections.size() * 2);
        for (size_t i = 0; i < selections.size(); ++i) {
            const auto& selected = selections[i];
            ERRARE("[client/item-preview] selection {} owner {} variant {}", i, selected.owner.to_ull(), selected.variant);
            require_with_context(live(selected.owner) && selected.owner.type == ObjectType::item
                    && std::none_of(selections.begin(), selections.begin() + i, [&](const auto& prior) { return prior.owner == selected.owner; }),
                "Invalid or repeated Item preview owner");
            for (const auto& source : sources) {
                staged.push_back({selected.owner, source.view, uint8_t(smalls::PropsetClient::toolset), {selected.variant}});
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

bool validate_workbench_item_previews(const WorkbenchItemPreviews& input, std::string& error)
{
    ERRARE("[client/item-preview] validate world {} subscription {} sequence {} owners {}", input.context.world, input.context.subscription, input.context.sequence, input.objects.size());
    try {
        require_with_context(input.context.world && input.context.sequence <= INT64_MAX
                && input.manifest_subscription && input.context.subscription > input.manifest_subscription && input.context.subscription <= INT64_MAX
                && input.generation && input.catalogue_generation && live(input.scope)
                && (input.scope.type == ObjectType::area || standalone_view_scope(input.scope)),
            "Invalid Item preview source context");
        require_with_context(!input.objects.empty() && input.objects.size() <= 8, "Item preview requires 1..8 owners");
        for (size_t i = 0; i < input.objects.size(); ++i) {
            const auto& object = input.objects[i];
            const auto& visual = object.visual;
            ERRARE("[client/item-preview] owner {} models {} mannequin {}", visual.owner.to_ull(), visual.models.size(), object.mannequin);
            require_with_context(live(visual.owner) && visual.owner.type == ObjectType::item
                    && std::none_of(input.objects.begin(), input.objects.begin() + i, [&](const auto& prior) { return prior.visual.owner == visual.owner; }),
                "Invalid or repeated Item preview owner");
            require_with_context(visual.models.size() <= 130 && visual.lights.empty() && visual.hold_animation.empty()
                    && object_visual_plt_color_mask_valid(visual.base_plt_color_mask),
                "Invalid Item preview visual rows or palette mask");
            require_with_context(object.display.error.empty() && visual.appearance >= -1 && visual.body_variant >= 0
                    && (object.mannequin ? object.display.valid() && visual.appearance >= 0 && object.display.models.size() <= 3
                                         : object.display.models.empty()),
                "Invalid Item preview rig or appearance");
            for (const auto scale : {object.display.wing_tail_scale, object.display.helmet_scale, object.display.hand_item_scale}) {
                require_with_context(std::isfinite(scale) && scale >= 0, "Item preview scale must be finite and nonnegative");
            }
            for (const auto& model : object.display.models) {
                (void)resource(model);
            }
            for (size_t j = 0; j < visual.models.size(); ++j) {
                const auto& model = visual.models[j];
                ERRARE("[client/item-preview] model row {} '{}' kind {} slot {} part {} source {} variation {} flags {} mask {}",
                    j, model.model.view(), model.kind, model.slot, model.part, model.source_part, model.model_part, model.flags, model.plt_color_mask);
                (void)resource(model.model.view());
                (void)resource(model.plt_texture.view(), true);
                (void)resource(model.attach_to.view(), true);
                (void)resource(model.attach_from.view(), true);
                require_with_context(model.kind >= ObjectVisualModelKind::root && model.kind <= ObjectVisualModelKind::creature_attachment
                        && (object.mannequin || model.kind == ObjectVisualModelKind::item_model)
                        && model.slot >= -1 && model.part >= -1 && model.source_part >= 0 && model.model_part >= 0
                        && object_visual_model_flags_valid(model.flags) && object_visual_plt_color_mask_valid(model.plt_color_mask),
                    "Invalid Item preview model metadata");
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_item_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, WorkbenchItemPreviews& output, std::string& error)
{
    ERRARE("[client/item-preview] receive world {} sequence {} results {}", input.context.world, input.context.sequence, input.results.size());
    try {
        std::array<PreviewRecordSource, 2> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)
            || !validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ItemPreviewSelection> selections;
        for (const auto& choice : request.records) {
            if (choice.view == sources[0].view) {
                require_with_context(choice.arguments.size() == 1, "Item preview requires one variant argument");
                selections.push_back({choice.owner, choice.arguments[0]});
            }
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_item_previews(bindings, manifest, selections, expected, error)) { return false; }
        require_with_context(expected == request.records, "Item preview requires complete ordered owner roles and matching variants");
        WorkbenchItemPreviews staged{input.context, input.scope, input.generation, input.manifest_subscription, input.catalogue_generation, {}};
        staged.objects.resize(selections.size());
        for (size_t i = 0; i < selections.size(); ++i) {
            ERRARE("[client/item-preview] decode owner {}", selections[i].owner.to_ull());
            auto& object = staged.objects[i];
            auto& visual = object.visual;
            visual.owner = selections[i].owner;
            const auto& setup = input.results[2 * i];
            require_with_context(setup.total == 1, "Item preview setup requires exactly one row");
            const auto& page = setup.pages.front();
            const auto& c = sources[0].columns;
            visual.appearance = page.integers[c[0]];
            visual.body_variant = page.integers[c[1]];
            visual.base_plt_color_mask = uint32_t(page.integers[c[3]]);
            colors(std::span{page.integers}.subspan(c[4], 10), visual.base_plt_colors);
            bool ended = false;
            for (size_t j = 0; j < 3; ++j) {
                const auto& name = page.strings[c[2] + j];
                if (name.empty()) {
                    ended = true;
                } else {
                    require_with_context(!ended, "Item preview root candidates contain a gap");
                    (void)resource(name);
                    object.display.models.push_back(name);
                }
            }
            object.display.wing_tail_scale = page.reals[c[5]];
            object.display.helmet_scale = page.reals[c[6]];
            object.display.hand_item_scale = page.reals[c[7]];
            object.display.humanoid = page.booleans[c[8]] != 0;
            object.display.hand_item_visible = page.booleans[c[9]] != 0;
            object.mannequin = page.booleans[c[10]] != 0;
            const auto& models = input.results[2 * i + 1];
            require_with_context(models.total <= 130, "Item preview model rows exceed 130");
            visual.models.reserve(models.total);
            const auto& cols = sources[1].columns;
            for (size_t p = 0; p < models.pages.size(); ++p) {
                const auto& values = models.pages[p];
                const auto count = std::min(smalls::record_snapshot_page_limit, models.total - uint32_t(p) * smalls::record_snapshot_page_limit);
                for (uint32_t r = 0; r < count; ++r) {
                    const auto number = [&](size_t col) { return values.integers[cols[col] * count + r]; };
                    const auto str = [&](size_t col) -> const std::string& { return values.strings[cols[col] * count + r]; };
                    auto& model = visual.models.emplace_back(ObjectVisualModel{
                        .model = resource(str(0)), .plt_texture = resource(str(1), true), .attach_to = resource(str(2), true), .attach_from = resource(str(3), true), .kind = number(4), .slot = number(5), .part = number(6), .source_part = number(7), .model_part = number(8), .flags = uint32_t(number(9)), .plt_color_mask = uint32_t(number(10))});
                    colors(std::span{values.integers}.subspan(cols[11] * count + r * 10, 10), model.plt_colors);
                }
            }
        }
        if (!validate_workbench_item_previews(staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

#include "workbench_body_preview.hpp"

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
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::boolean}};
constexpr std::array model_columns{
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::resref},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::integer}, PreviewRecordColumn{DataValueType::integer}};
const std::array<PreviewRecordShape, 2> shapes{{{setup_columns}, {model_columns}}};

std::array<PreviewRecordSource, 2> sources(std::span<const BodyPreviewBinding> bindings, const PropsetManifest& manifest)
{
    std::array<PreviewRecordSource, 2> output;
    std::string error;
    if (!resolve_preview_record_sources(bindings, manifest, shapes, output, error)) { throw std::runtime_error(error_with_context(error)); }
    return output;
}
void text(std::string_view value, size_t limit, bool empty = false)
{
    require_with_context((empty || !value.empty()) && value.size() <= limit && value.find('\0') == value.npos,
        "Body preview name is empty, oversized or contains NUL");
    try {
        (void)nlohmann::json(value).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
bool live(ObjectHandle owner)
{
    return owner.id != object_invalid && owner.version != ObjectHandle::max_version && owner.type != ObjectType::invalid;
}
} // namespace

bool load_body_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<BodyPreviewBinding>& output, std::string& error)
{
    return load_preview_record_bindings(runtime, module, "__toolset_body_preview_bindings_v1", shapes, output, error);
}

bool select_workbench_body_previews(std::span<const BodyPreviewBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/body-preview] select world {} schema {} owners {}", manifest.world, manifest.generation, owners.size());
    try {
        require_with_context(!owners.empty() && owners.size() <= 8, "Body preview requires 1..8 owners");
        const auto selected = sources(bindings, manifest);
        std::vector<InformationRecordSelection> staged;
        staged.reserve(owners.size() * 2);
        for (size_t i = 0; i < owners.size(); ++i) {
            require_with_context(live(owners[i]) && owners[i].type == ObjectType::creature
                    && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Invalid or repeated body preview owner");
            for (const auto& source : selected) {
                staged.push_back({owners[i], source.view, uint8_t(smalls::PropsetClient::toolset), {}});
            }
        }
        if (!validate_record_selections(manifest, staged, error)) { return false; }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_workbench_body_previews(const WorkbenchBodyPreviews& input, std::string& error)
{
    ERRARE("[client/body-preview] validate world {} subscription {} sequence {} owners {}", input.context.world, input.context.subscription, input.context.sequence, input.objects.size());
    try {
        require_with_context(input.context.world && input.context.sequence <= INT64_MAX
                && input.manifest_subscription && input.context.subscription > input.manifest_subscription && input.context.subscription <= INT64_MAX
                && input.generation && input.catalogue_generation
                && live(input.scope) && (input.scope.type == ObjectType::area || standalone_view_scope(input.scope)),
            "Invalid body preview source context");
        require_with_context(!input.objects.empty() && input.objects.size() <= 8, "Body preview requires 1..8 owners");
        for (size_t i = 0; i < input.objects.size(); ++i) {
            const auto& row = input.objects[i];
            ERRARE("[client/body-preview] owner {} models {}", row.owner.to_ull(), row.models.size());
            require_with_context(live(row.owner) && row.owner.type == ObjectType::creature
                    && std::none_of(input.objects.begin(), input.objects.begin() + i, [&](const auto& prior) { return prior.owner == row.owner; }),
                "Invalid or repeated body preview owner");
            require_with_context(row.selection.appearance >= 0 && row.selection.body_variant >= 0 && row.display.valid()
                    && row.display.models.size() <= 3 && row.models.size() <= 130,
                "Invalid body preview appearance or row count");
            for (const auto scale : {row.display.wing_tail_scale, row.display.helmet_scale, row.display.hand_item_scale}) {
                require_with_context(std::isfinite(scale) && scale >= 0, "Body preview scale must be finite and nonnegative");
            }
            for (const auto& root : row.display.models) {
                text(root, Resref::maximum_size);
            }
            require_with_context(object_visual_plt_color_mask_valid(row.palette_mask), "Invalid body preview palette mask");
            for (size_t j = 0; j < row.models.size(); ++j) {
                const auto& model = row.models[j];
                ERRARE("[client/body-preview] model row {} '{}' kind {} slot {} part {} source {} variation {} flags {} mask {}",
                    j, std::string_view{model.model}, model.kind, model.slot, model.part, model.source_part, model.model_part, model.flags, model.plt_color_mask);
                text(model.model, Resref::maximum_size);
                for (const auto* name : {&model.plt_texture, &model.attach_to, &model.attach_from}) {
                    text(*name, Resref::maximum_size, true);
                }
                require_with_context(model.kind >= ObjectVisualModelKind::root && model.kind <= ObjectVisualModelKind::creature_attachment
                        && model.slot >= -1 && model.source_part >= 0 && model.model_part >= 0
                        && object_visual_model_flags_valid(model.flags) && !model.plt_color_mask,
                    "Invalid body preview model metadata");
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_body_previews(std::span<const BodyPreviewBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, WorkbenchBodyPreviews& output, std::string& error)
{
    ERRARE("[client/body-preview] receive world {} sequence {} results {}", input.context.world, input.context.sequence, input.results.size());
    try {
        const auto selected = sources(bindings, manifest);
        if (!validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ObjectHandle> owners;
        for (const auto& choice : request.records) {
            if (choice.view == selected[0].view) { owners.push_back(choice.owner); }
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_body_previews(bindings, manifest, owners, expected, error)) { return false; }
        require_with_context(expected == request.records, "Body preview requires complete ordered owner roles");
        WorkbenchBodyPreviews staged{input.context, input.scope, input.generation, input.manifest_subscription, input.catalogue_generation, {}};
        staged.objects.resize(owners.size());
        for (size_t i = 0; i < owners.size(); ++i) {
            ERRARE("[client/body-preview] decode owner {}", owners[i].to_ull());
            auto& dest = staged.objects[i];
            dest.owner = owners[i];
            const auto& setup = input.results[2 * i];
            require_with_context(setup.total == 1, "Body preview setup requires exactly one row");
            const auto& page = setup.pages.front();
            const auto& c = selected[0].columns;
            dest.selection = {page.integers[c[0]], page.integers[c[1]]};
            dest.palette_mask = uint32_t(page.integers[c[3]]);
            bool ended = false;
            for (size_t j = 0; j < 3; ++j) {
                const auto& name = page.strings[c[2] + j];
                if (name.empty()) {
                    ended = true;
                } else {
                    require_with_context(!ended, "Body preview root candidates contain a gap");
                    dest.display.models.push_back(name);
                }
            }
            for (size_t j = 0; j < 10; ++j) {
                const auto color = page.integers[c[4] + j];
                require_with_context(color >= 0 && color <= 255, "Body preview palette value is outside byte range");
                dest.colors.data[j] = uint8_t(color);
            }
            dest.display.wing_tail_scale = page.reals[c[5]];
            dest.display.helmet_scale = page.reals[c[6]];
            dest.display.hand_item_scale = page.reals[c[7]];
            dest.display.humanoid = page.booleans[c[8]] != 0;
            dest.display.hand_item_visible = page.booleans[c[9]] != 0;
            const auto& models = input.results[2 * i + 1];
            require_with_context(models.total <= 130, "Body preview model rows exceed 130");
            dest.models.reserve(models.total);
            const auto& cols = selected[1].columns;
            for (size_t p = 0; p < models.pages.size(); ++p) {
                const auto& values = models.pages[p];
                const auto count = std::min(smalls::record_snapshot_page_limit, models.total - uint32_t(p) * smalls::record_snapshot_page_limit);
                for (uint32_t r = 0; r < count; ++r) {
                    const auto number = [&](size_t col) { return values.integers[cols[col] * count + r]; };
                    const auto str = [&](size_t col) -> const std::string& { return values.strings[cols[col] * count + r]; };
                    dest.models.push_back({.model = str(0), .plt_texture = str(1), .attach_to = str(2), .attach_from = str(3), .kind = number(4), .slot = number(5), .part = number(6), .source_part = number(7), .model_part = number(8), .flags = uint32_t(number(9))});
                }
            }
        }
        if (!validate_workbench_body_previews(staged, error)) { return false; }
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

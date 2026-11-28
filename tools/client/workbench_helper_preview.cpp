#include "workbench_helper_preview.hpp"

#include <nw/util/error_context.hpp>

#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>

namespace nw::toolset {
namespace {
using namespace server;
using smalls::DataValueType;
constexpr std::array columns{
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::integer},
    PreviewRecordColumn{DataValueType::resref}, PreviewRecordColumn{DataValueType::string},
    PreviewRecordColumn{DataValueType::floating, 3}, PreviewRecordColumn{DataValueType::floating, 3},
    PreviewRecordColumn{DataValueType::floating, 3}, PreviewRecordColumn{DataValueType::floating, 3},
    PreviewRecordColumn{DataValueType::boolean}, PreviewRecordColumn{DataValueType::boolean}};
const std::array<PreviewRecordShape, 1> shapes{{{columns}}};

bool valid_owner(ObjectHandle owner)
{
    return owner.id != object_invalid && owner.version != ObjectHandle::max_version
        && (owner.type == ObjectType::sound || owner.type == ObjectType::store || owner.type == ObjectType::waypoint);
}
void text(std::string_view value, size_t limit)
{
    ERRARE("[client/helper-preview] text bytes {} limit {}", value.size(), limit);
    require_with_context(value.size() <= limit && value.find('\0') == value.npos,
        "Helper preview text is oversized or contains NUL");
    try {
        (void)nlohmann::json(value).dump();
    } catch (const std::exception& ex) {
        throw std::runtime_error(error_with_context(ex.what()));
    }
}
} // namespace

bool load_helper_preview_bindings(smalls::Runtime& runtime, std::string_view module,
    std::vector<PreviewRecordBinding>& output, std::string& error)
{
    return load_preview_record_bindings(runtime, module, "__toolset_helper_preview_bindings_v1", shapes, output, error);
}

bool select_workbench_helper_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, std::span<const ObjectHandle> owners,
    std::vector<InformationRecordSelection>& output, std::string& error)
{
    ERRARE("[client/helper-preview] select world {} generation {} owners {}", manifest.world, manifest.generation, owners.size());
    try {
        require_with_context(!owners.empty() && owners.size() <= smalls::record_snapshot_batch_limit, "Helper preview requires 1..16 owners");
        std::array<PreviewRecordSource, 1> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)) { return false; }
        std::vector<InformationRecordSelection> staged;
        staged.reserve(owners.size());
        for (size_t i = 0; i < owners.size(); ++i) {
            ERRARE("[client/helper-preview] selection {} owner {}", i, owners[i].to_ull());
            require_with_context(valid_owner(owners[i]) && std::find(owners.begin(), owners.begin() + i, owners[i]) == owners.begin() + i,
                "Invalid or repeated helper preview owner");
            staged.push_back({owners[i], sources[0].view, uint8_t(smalls::PropsetClient::toolset), {}});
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

bool validate_workbench_helper_previews(const WorkbenchHelperPreviews& input, std::string& error)
{
    ERRARE("[client/helper-preview] validate world {} subscription {} sequence {} owners {}",
        input.context.world, input.context.subscription, input.context.sequence, input.objects.size());
    try {
        require_with_context(input.context.world && input.context.sequence <= INT64_MAX && input.manifest_subscription
                && input.context.subscription > input.manifest_subscription && input.context.subscription <= INT64_MAX
                && input.generation && input.catalogue_generation && input.scope.id != object_invalid
                && input.scope.version != ObjectHandle::max_version
                && (input.scope.type == ObjectType::area || standalone_view_scope(input.scope)),
            "Invalid helper preview source context");
        require_with_context(!input.objects.empty() && input.objects.size() <= smalls::record_snapshot_batch_limit, "Helper preview requires 1..16 owners");
        for (size_t i = 0; i < input.objects.size(); ++i) {
            const auto& object = input.objects[i];
            ERRARE("[client/helper-preview] row {} owner {} appearance {} available {}", i, object.owner.to_ull(), object.appearance, object.available);
            require_with_context(valid_owner(object.owner) && std::none_of(input.objects.begin(), input.objects.begin() + i, [&](const auto& prior) { return prior.owner == object.owner; }),
                "Invalid or repeated helper preview owner");
            require_with_context(object.appearance >= -1, "Invalid helper preview appearance");
            text(object.model.view(), Resref::maximum_size);
            text(object.diagnostic, smalls::record_snapshot_text_limit);
            ERRARE("[client/helper-preview] position ({}, {}, {}) orientation ({}, {}, {}) scale ({}, {}, {})",
                object.position.x, object.position.y, object.position.z, object.orientation.x, object.orientation.y,
                object.orientation.z, object.scale.x, object.scale.y, object.scale.z);
            for (const auto& values : {object.position, object.orientation, object.scale}) {
                require_with_context(std::isfinite(values.x) && std::isfinite(values.y) && std::isfinite(values.z),
                    "Helper preview placement must be finite");
            }
            require_with_context(object.scale.x > 0 && object.scale.y > 0 && object.scale.z > 0, "Helper preview scale must be positive");
            const auto& sound = object.sound;
            ERRARE("[client/helper-preview] Sound range [{}, {}] elevation {} positional {} random {}",
                sound.distance_min, sound.distance_max, sound.elevation, sound.positional, sound.random_position);
            require_with_context(std::isfinite(sound.distance_min) && std::isfinite(sound.distance_max) && std::isfinite(sound.elevation)
                    && sound.distance_min >= 0 && sound.distance_max >= sound.distance_min,
                "Invalid helper preview Sound range or elevation");
            require_with_context(object.available || object.model.empty(), "Unavailable helper preview must not contain a model");
            if (!object.available || object.owner.type != ObjectType::sound) {
                require_with_context(sound.distance_min == 0 && sound.distance_max == 0 && sound.elevation == 0
                        && !sound.positional && !sound.random_position,
                    "Unavailable or non-Sound helper contains Sound data");
            }
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool build_workbench_helper_previews(std::span<const PreviewRecordBinding> bindings,
    const PropsetManifest& manifest, const ViewInterestMessage& request,
    const InformationRecordsView& input, WorkbenchHelperPreviews& output, std::string& error)
{
    ERRARE("[client/helper-preview] receive world {} sequence {} results {}", input.context.world, input.context.sequence, input.results.size());
    try {
        std::array<PreviewRecordSource, 1> sources;
        if (!resolve_preview_record_sources(bindings, manifest, shapes, sources, error)
            || !validate_information_records(manifest, request, input, error)) { return false; }
        std::vector<ObjectHandle> owners;
        for (const auto& choice : request.records) {
            owners.push_back(choice.owner);
        }
        std::vector<InformationRecordSelection> expected;
        if (!select_workbench_helper_previews(bindings, manifest, owners, expected, error)) { return false; }
        require_with_context(expected == request.records, "Helper preview requires one ordered setup role per owner");
        WorkbenchHelperPreviews staged{input.context, input.scope, input.generation, input.manifest_subscription, input.catalogue_generation, {}};
        staged.objects.reserve(owners.size());
        const auto& c = sources[0].columns;
        for (size_t i = 0; i < owners.size(); ++i) {
            const auto& result = input.results[i];
            ERRARE("[client/helper-preview] decode owner {} rows {}", owners[i].to_ull(), result.total);
            require_with_context(result.total == 1, "Helper preview requires exactly one row per owner");
            const auto& page = result.pages.front();
            const auto vector = [&](size_t column) { return glm::vec3{page.reals[c[column]], page.reals[c[column] + 1], page.reals[c[column] + 2]}; };
            // Validate before Resref construction can truncate an invalid wire name.
            text(page.strings[c[2]], Resref::maximum_size);
            auto& object = staged.objects.emplace_back();
            object.owner = owners[i];
            object.available = page.booleans[c[0]] != 0;
            object.appearance = page.integers[c[1]];
            object.model = Resref{page.strings[c[2]]};
            object.diagnostic = page.strings[c[3]];
            object.position = vector(4);
            object.orientation = vector(5);
            object.scale = vector(6);
            const auto sound = vector(7);
            object.sound = {sound.x, sound.y, sound.z, page.booleans[c[8]] != 0, page.booleans[c[9]] != 0};
        }
        if (!validate_workbench_helper_previews(staged, error)) { return false; }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

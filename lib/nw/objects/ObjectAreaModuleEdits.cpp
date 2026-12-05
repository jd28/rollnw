#include "ObjectAreaModuleEdits.hpp"

#include "../kernel/Kernel.hpp"
#include "../util/error_context.hpp"
#include "Area.hpp"
#include "Module.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace nw {
namespace {

bool valid_value(const ObjectNativeFieldSpec& spec, const ObjectNativeScalarValue& value) noexcept
{
    if (value.is_real != spec.is_real) { return false; }
    if (spec.is_real) {
        return std::isfinite(value.real);
    }
    return value.integer >= spec.min_value && value.integer <= spec.max_value;
}

ObjectNativeScalarValue read_area_field(const Area& area, ObjectAreaField field) noexcept
{
    ObjectNativeScalarValue value{};
    switch (field) {
    case ObjectAreaField::day_night_cycle:
        value.integer = static_cast<int32_t>(area.weather.day_night_cycle);
        break;
    case ObjectAreaField::is_night:
        value.integer = static_cast<int32_t>(area.weather.is_night);
        break;
    case ObjectAreaField::sun_shadows:
        value.integer = static_cast<int32_t>(area.weather.sun_shadows);
        break;
    case ObjectAreaField::moon_shadows:
        value.integer = static_cast<int32_t>(area.weather.moon_shadows);
        break;
    case ObjectAreaField::chance_rain:
        value.integer = area.weather.chance_rain;
        break;
    case ObjectAreaField::chance_snow:
        value.integer = area.weather.chance_snow;
        break;
    case ObjectAreaField::chance_lightning:
        value.integer = area.weather.chance_lightning;
        break;
    case ObjectAreaField::wind_power:
        value.integer = area.weather.wind_power;
        break;
    case ObjectAreaField::fog_sun_amount:
        value.integer = static_cast<int32_t>(area.weather.fog_sun_amount);
        break;
    case ObjectAreaField::fog_moon_amount:
        value.integer = static_cast<int32_t>(area.weather.fog_moon_amount);
        break;
    case ObjectAreaField::fog_clip_distance:
        value.is_real = true;
        value.real = area.weather.fog_clip_distance;
        break;
    case ObjectAreaField::lighting_scheme:
        value.integer = static_cast<int32_t>(area.weather.lighting_scheme);
        break;
    case ObjectAreaField::color_sun_ambient:
        value.integer = static_cast<int32_t>(area.weather.color_sun_ambient & 0xFFFFFFu);
        break;
    case ObjectAreaField::color_sun_diffuse:
        value.integer = static_cast<int32_t>(area.weather.color_sun_diffuse & 0xFFFFFFu);
        break;
    case ObjectAreaField::color_sun_fog:
        value.integer = static_cast<int32_t>(area.weather.color_sun_fog & 0xFFFFFFu);
        break;
    case ObjectAreaField::color_moon_ambient:
        value.integer = static_cast<int32_t>(area.weather.color_moon_ambient & 0xFFFFFFu);
        break;
    case ObjectAreaField::color_moon_diffuse:
        value.integer = static_cast<int32_t>(area.weather.color_moon_diffuse & 0xFFFFFFu);
        break;
    case ObjectAreaField::color_moon_fog:
        value.integer = static_cast<int32_t>(area.weather.color_moon_fog & 0xFFFFFFu);
        break;
    case ObjectAreaField::no_rest:
        value.integer = static_cast<int32_t>(area.no_rest);
        break;
    case ObjectAreaField::pvp:
        value.integer = static_cast<int32_t>(area.pvp);
        break;
    case ObjectAreaField::shadow_opacity:
        value.integer = static_cast<int32_t>(area.shadow_opacity);
        break;
    case ObjectAreaField::skybox:
        value.integer = static_cast<int32_t>(area.skybox);
        break;
    case ObjectAreaField::loadscreen:
        value.integer = static_cast<int32_t>(area.loadscreen);
        break;
    case ObjectAreaField::listen_check_mod:
        value.integer = area.listen_check_mod;
        break;
    case ObjectAreaField::spot_check_mod:
        value.integer = area.spot_check_mod;
        break;
    case ObjectAreaField::flag_interior:
        value.integer = to_bool(area.flags & AreaFlags::interior) ? 1 : 0;
        break;
    case ObjectAreaField::flag_underground:
        value.integer = to_bool(area.flags & AreaFlags::underground) ? 1 : 0;
        break;
    case ObjectAreaField::flag_natural:
        value.integer = to_bool(area.flags & AreaFlags::natural) ? 1 : 0;
        break;
    case ObjectAreaField::count:
        break;
    }
    return value;
}

void write_area_field(Area& area, ObjectAreaField field, const ObjectNativeScalarValue& value) noexcept
{
    auto set_flag = [&](AreaFlags flag) {
        if (value.integer != 0) {
            area.flags |= flag;
        } else {
            area.flags &= ~flag;
        }
    };
    switch (field) {
    case ObjectAreaField::day_night_cycle:
        area.weather.day_night_cycle = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::is_night:
        area.weather.is_night = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::sun_shadows:
        area.weather.sun_shadows = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::moon_shadows:
        area.weather.moon_shadows = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::chance_rain:
        area.weather.chance_rain = value.integer;
        return;
    case ObjectAreaField::chance_snow:
        area.weather.chance_snow = value.integer;
        return;
    case ObjectAreaField::chance_lightning:
        area.weather.chance_lightning = value.integer;
        return;
    case ObjectAreaField::wind_power:
        area.weather.wind_power = value.integer;
        return;
    case ObjectAreaField::fog_sun_amount:
        area.weather.fog_sun_amount = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::fog_moon_amount:
        area.weather.fog_moon_amount = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::fog_clip_distance:
        area.weather.fog_clip_distance = value.real;
        return;
    case ObjectAreaField::lighting_scheme:
        area.weather.lighting_scheme = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::color_sun_ambient:
        area.weather.color_sun_ambient = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::color_sun_diffuse:
        area.weather.color_sun_diffuse = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::color_sun_fog:
        area.weather.color_sun_fog = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::color_moon_ambient:
        area.weather.color_moon_ambient = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::color_moon_diffuse:
        area.weather.color_moon_diffuse = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::color_moon_fog:
        area.weather.color_moon_fog = static_cast<uint32_t>(value.integer);
        return;
    case ObjectAreaField::no_rest:
        area.no_rest = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::pvp:
        area.pvp = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::shadow_opacity:
        area.shadow_opacity = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::skybox:
        area.skybox = static_cast<uint8_t>(value.integer);
        return;
    case ObjectAreaField::loadscreen:
        area.loadscreen = static_cast<uint16_t>(value.integer);
        return;
    case ObjectAreaField::listen_check_mod:
        area.listen_check_mod = value.integer;
        return;
    case ObjectAreaField::spot_check_mod:
        area.spot_check_mod = value.integer;
        return;
    case ObjectAreaField::flag_interior:
        set_flag(AreaFlags::interior);
        return;
    case ObjectAreaField::flag_underground:
        set_flag(AreaFlags::underground);
        return;
    case ObjectAreaField::flag_natural:
        set_flag(AreaFlags::natural);
        return;
    case ObjectAreaField::count:
        return;
    }
}

ObjectNativeScalarValue read_module_field(const Module& mod, ObjectModuleField field, uint8_t slot) noexcept
{
    ObjectNativeScalarValue value{};
    switch (field) {
    case ObjectModuleField::creator:
        value.integer = mod.creator;
        break;
    case ObjectModuleField::expansion_pack:
        value.integer = static_cast<int32_t>(mod.expansion_pack);
        break;
    case ObjectModuleField::xpscale:
        value.integer = static_cast<int32_t>(mod.xpscale);
        break;
    case ObjectModuleField::dawn_hour:
        value.integer = static_cast<int32_t>(mod.dawn_hour);
        break;
    case ObjectModuleField::dusk_hour:
        value.integer = static_cast<int32_t>(mod.dusk_hour);
        break;
    case ObjectModuleField::minutes_per_hour:
        value.integer = static_cast<int32_t>(mod.minutes_per_hour);
        break;
    case ObjectModuleField::start_year:
        value.integer = static_cast<int32_t>(mod.start_year);
        break;
    case ObjectModuleField::start_month:
        value.integer = static_cast<int32_t>(mod.start_month);
        break;
    case ObjectModuleField::start_day:
        value.integer = static_cast<int32_t>(mod.start_day);
        break;
    case ObjectModuleField::start_hour:
        value.integer = static_cast<int32_t>(mod.start_hour);
        break;
    case ObjectModuleField::entry_position:
        value.is_real = true;
        value.real = mod.entry_position[slot];
        break;
    case ObjectModuleField::entry_orientation:
        value.is_real = true;
        value.real = mod.entry_orientation[slot];
        break;
    case ObjectModuleField::count:
        break;
    }
    return value;
}

void write_module_field(Module& mod, ObjectModuleField field, uint8_t slot, const ObjectNativeScalarValue& value) noexcept
{
    switch (field) {
    case ObjectModuleField::creator:
        mod.creator = value.integer;
        return;
    case ObjectModuleField::expansion_pack:
        mod.expansion_pack = static_cast<uint16_t>(value.integer);
        return;
    case ObjectModuleField::xpscale:
        mod.xpscale = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::dawn_hour:
        mod.dawn_hour = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::dusk_hour:
        mod.dusk_hour = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::minutes_per_hour:
        mod.minutes_per_hour = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::start_year:
        mod.start_year = static_cast<uint32_t>(value.integer);
        return;
    case ObjectModuleField::start_month:
        mod.start_month = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::start_day:
        mod.start_day = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::start_hour:
        mod.start_hour = static_cast<uint8_t>(value.integer);
        return;
    case ObjectModuleField::entry_position:
        mod.entry_position[slot] = value.real;
        return;
    case ObjectModuleField::entry_orientation:
        mod.entry_orientation[slot] = value.real;
        return;
    case ObjectModuleField::count:
        return;
    }
}

ObjectNativeScalarValue read_target(const ObjectBase& base, const ObjectAreaModuleTarget& target) noexcept
{
    if (target.kind == ObjectNativeFieldKind::area) {
        return read_area_field(*base.as_area(), static_cast<ObjectAreaField>(target.field));
    }
    return read_module_field(*base.as_module(), static_cast<ObjectModuleField>(target.field), target.slot);
}

void write_target(ObjectBase& base, const ObjectAreaModuleTarget& target, const ObjectNativeScalarValue& value) noexcept
{
    if (target.kind == ObjectNativeFieldKind::area) {
        write_area_field(*base.as_area(), static_cast<ObjectAreaField>(target.field), value);
        return;
    }
    write_module_field(*base.as_module(), static_cast<ObjectModuleField>(target.field), target.slot, value);
}

void check_targets(std::span<const ObjectAreaModuleTarget> targets, FieldEditFailure& reason)
{
    reason = FieldEditFailure::unavailable;
    require_with_context(targets.size() <= object_area_module_slots_limit, "Area/Module fields exceed 128 slots");
    std::array<ObjectHandle, object_area_module_owners_limit> owners{};
    size_t count = 0;
    auto& objects = kernel::objects();
    for (size_t i = 0; i < targets.size(); ++i) {
        const auto target = targets[i];
        ERRARE("[objects/area_module] row={} owner={} kind={} field={} slot={}",
            i, target.owner.to_ull(), int(target.kind), int(target.field), int(target.slot));
        reason = FieldEditFailure::unavailable;
        const auto* spec = object_native_field_spec(target.kind, target.field);
        require_with_context(spec != nullptr && target.slot < spec->extent, "Invalid Area/Module field or slot");
        require_with_context(std::ranges::find(targets.first(i), target) == targets.first(i).end(),
            "Duplicate Area/Module field slot");
        const auto used = std::span{owners}.first(count);
        if (std::ranges::find(used, target.owner) == used.end()) {
            require_with_context(count < owners.size(), "Area/Module fields exceed 16 owners");
            owners[count++] = target.owner;
        }
        reason = FieldEditFailure::target_changed;
        const auto* base = objects.get_object_base(target.owner);
        const bool owner_ok = target.kind == ObjectNativeFieldKind::area
            ? (target.owner.type == ObjectType::area && base && base->as_area() != nullptr)
            : (target.owner.type == ObjectType::module && base && base->as_module() != nullptr);
        require_with_context(owner_ok, "Invalid Area/Module field owner");
    }
}

} // namespace

bool find_object_area_field(std::string_view name, ObjectAreaField& out) noexcept
{
    for (size_t i = 0; i < kObjectAreaFieldSpecs.size(); ++i) {
        if (kObjectAreaFieldSpecs[i].name == name) {
            out = static_cast<ObjectAreaField>(i);
            return true;
        }
    }
    return false;
}

bool find_object_module_field(std::string_view name, ObjectModuleField& out) noexcept
{
    for (size_t i = 0; i < kObjectModuleFieldSpecs.size(); ++i) {
        if (kObjectModuleFieldSpecs[i].name == name) {
            out = static_cast<ObjectModuleField>(i);
            return true;
        }
    }
    return false;
}

const ObjectNativeFieldSpec* object_native_field_spec(ObjectNativeFieldKind kind, uint32_t field) noexcept
{
    if (kind == ObjectNativeFieldKind::area) {
        return field < kObjectAreaFieldSpecs.size() ? &kObjectAreaFieldSpecs[field] : nullptr;
    }
    if (kind == ObjectNativeFieldKind::module) {
        return field < kObjectModuleFieldSpecs.size() ? &kObjectModuleFieldSpecs[field] : nullptr;
    }
    return nullptr;
}

PreparedObjectAreaModuleFields::PreparedObjectAreaModuleFields(PreparedObjectAreaModuleFields&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectAreaModuleFields& PreparedObjectAreaModuleFields::operator=(PreparedObjectAreaModuleFields&& other) noexcept
{
    if (this != &other) {
        rows_ = other.rows_;
        count_ = std::exchange(other.count_, 0);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool capture_object_area_module_fields(std::span<const ObjectAreaModuleTarget> input,
    std::span<ObjectAreaModuleAssignment> output, std::string& error)
{
    ERRARE("[objects/area_module] capture count={}", input.size());
    try {
        require_with_context(input.size() == output.size(), "Area/Module capture requires matching output span");
        FieldEditFailure reason = FieldEditFailure::unavailable;
        check_targets(input, reason);
        std::array<ObjectAreaModuleAssignment, object_area_module_slots_limit> staged{};
        auto& objects = kernel::objects();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto target = input[i];
            const auto* base = objects.get_object_base(target.owner);
            const auto value = read_target(*base, target);
            staged[i] = {target, value, value};
        }
        std::copy_n(staged.begin(), input.size(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_area_module_fields(std::span<const ObjectAreaModuleAssignment> input,
    uint64_t service_generation, PreparedObjectAreaModuleFields& output,
    std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/area_module] prepare count={} generation={}", input.size(), service_generation);
    auto reason = FieldEditFailure::unavailable;
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(),
            "Stale Area/Module field service generation");
        require_with_context(input.size() <= object_area_module_slots_limit, "Area/Module fields exceed 128 slots");
        std::array<ObjectAreaModuleTarget, object_area_module_slots_limit> targets{};
        for (size_t i = 0; i < input.size(); ++i) {
            targets[i] = input[i].target;
        }
        check_targets(std::span{targets}.first(input.size()), reason);
        PreparedObjectAreaModuleFields staged;
        auto& objects = kernel::objects();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            const auto* spec = object_native_field_spec(row.target.kind, row.target.field);
            reason = FieldEditFailure::unavailable;
            require_with_context(spec && valid_value(*spec, row.expected) && valid_value(*spec, row.desired),
                "Invalid Area/Module field assignment value");
            const auto* base = objects.get_object_base(row.target.owner);
            const auto current = read_target(*base, row.target);
            reason = FieldEditFailure::value_changed;
            require_with_context(current.exact_equals(row.expected), "Area/Module field value changed before preparation");
            staged.rows_[i] = row;
        }
        staged.count_ = input.size();
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        if (failure) { *failure = reason; }
        return false;
    }
}

bool PreparedObjectAreaModuleFields::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    auto& objects = kernel::objects();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        const auto* base = objects.get_object_base(row.target.owner);
        const bool owner_ok = row.target.kind == ObjectNativeFieldKind::area
            ? (row.target.owner.type == ObjectType::area && base && base->as_area() != nullptr)
            : (row.target.owner.type == ObjectType::module && base && base->as_module() != nullptr);
        if (!owner_ok || !read_target(*base, row.target).exact_equals(row.expected)) { return false; }
    }
    return true;
}

void PreparedObjectAreaModuleFields::publish_unchecked() noexcept
{
    auto& objects = kernel::objects();
    for (size_t i = 0; i < count_; ++i) {
        const auto& row = rows_[i];
        write_target(*objects.get_object_base(row.target.owner), row.target, row.desired);
    }
    generation_ = 0;
    count_ = 0;
}

bool publish_object_area_module_fields(PreparedObjectAreaModuleFields&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}

} // namespace nw

#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectHandle.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

namespace nw::smalls {
struct Runtime;
}

namespace nw {

enum class ObjectAreaField : uint8_t {
    day_night_cycle = 0,
    is_night,
    sun_shadows,
    moon_shadows,
    chance_rain,
    chance_snow,
    chance_lightning,
    wind_power,
    fog_sun_amount,
    fog_moon_amount,
    fog_clip_distance,
    lighting_scheme,
    color_sun_ambient,
    color_sun_diffuse,
    color_sun_fog,
    color_moon_ambient,
    color_moon_diffuse,
    color_moon_fog,
    no_rest,
    pvp,
    shadow_opacity,
    skybox,
    loadscreen,
    listen_check_mod,
    spot_check_mod,
    flag_interior,
    flag_underground,
    flag_natural,
    count,
};

enum class ObjectModuleField : uint8_t {
    creator = 0,
    expansion_pack,
    xpscale,
    dawn_hour,
    dusk_hour,
    minutes_per_hour,
    start_year,
    start_month,
    start_day,
    start_hour,
    entry_position,
    entry_orientation,
    count,
};

enum class ObjectNativeFieldKind : uint8_t {
    area = 0,
    module = 1,
};

struct ObjectNativeFieldSpec {
    std::string_view name;
    bool is_real = false;
    uint8_t extent = 1;
    int32_t min_value = std::numeric_limits<int32_t>::min();
    int32_t max_value = std::numeric_limits<int32_t>::max();
    bool in_weather_object = false;
    uint32_t area_flag_mask = 0;
};

constexpr std::array<ObjectNativeFieldSpec, static_cast<size_t>(ObjectAreaField::count)> kObjectAreaFieldSpecs{{
    {"day_night_cycle", false, 1, 0, 1, true, 0},
    {"is_night", false, 1, 0, 1, true, 0},
    {"sun_shadows", false, 1, 0, 1, true, 0},
    {"moon_shadows", false, 1, 0, 1, true, 0},
    {"chance_rain", false, 1, 0, 100, true, 0},
    {"chance_snow", false, 1, 0, 100, true, 0},
    {"chance_lightning", false, 1, 0, 100, true, 0},
    {"wind_power", false, 1, 0, 2, true, 0},
    {"fog_sun_amount", false, 1, 0, 15, true, 0},
    {"fog_moon_amount", false, 1, 0, 15, true, 0},
    {"fog_clip_distance", true, 1, 0, 0, true, 0},
    {"lighting_scheme", false, 1, 0, 255, true, 0},
    {"color_sun_ambient", false, 1, 0, 0xFFFFFF, true, 0},
    {"color_sun_diffuse", false, 1, 0, 0xFFFFFF, true, 0},
    {"color_sun_fog", false, 1, 0, 0xFFFFFF, true, 0},
    {"color_moon_ambient", false, 1, 0, 0xFFFFFF, true, 0},
    {"color_moon_diffuse", false, 1, 0, 0xFFFFFF, true, 0},
    {"color_moon_fog", false, 1, 0, 0xFFFFFF, true, 0},
    {"no_rest", false, 1, 0, 1, false, 0},
    {"pvp", false, 1, 0, 2, false, 0},
    {"shadow_opacity", false, 1, 0, 100, false, 0},
    {"skybox", false, 1, 0, 255, false, 0},
    {"loadscreen", false, 1, 0, 65535, false, 0},
    {"listen_check_mod", false, 1, -128, 127, false, 0},
    {"spot_check_mod", false, 1, -128, 127, false, 0},
    {"flag_interior", false, 1, 0, 1, false, 0x0001u},
    {"flag_underground", false, 1, 0, 1, false, 0x0002u},
    {"flag_natural", false, 1, 0, 1, false, 0x0004u},
}};

constexpr std::array<ObjectNativeFieldSpec, static_cast<size_t>(ObjectModuleField::count)> kObjectModuleFieldSpecs{{
    {"creator", false, 1, std::numeric_limits<int32_t>::min(), std::numeric_limits<int32_t>::max(), false, 0},
    {"expansion_pack", false, 1, 0, 65535, false, 0},
    {"xpscale", false, 1, 0, 100, false, 0},
    {"dawn_hour", false, 1, 0, 23, false, 0},
    {"dusk_hour", false, 1, 0, 23, false, 0},
    {"minutes_per_hour", false, 1, 0, 60, false, 0},
    {"start_year", false, 1, 0, 32000, false, 0},
    {"start_month", false, 1, 0, 12, false, 0},
    {"start_day", false, 1, 0, 28, false, 0},
    {"start_hour", false, 1, 0, 23, false, 0},
    {"entry_position", true, 3, 0, 0, false, 0},
    {"entry_orientation", true, 2, 0, 0, false, 0},
}};

struct AreaWeather;
using AreaColorMember = uint32_t AreaWeather::*;
// Only the six packed RGB fields have a color member. Reject invalid IDs before narrowing.
AreaColorMember object_area_color_member(uint32_t field) noexcept;

bool find_object_area_field(std::string_view name, ObjectAreaField& out) noexcept;
bool find_object_module_field(std::string_view name, ObjectModuleField& out) noexcept;
const ObjectNativeFieldSpec* object_native_field_spec(ObjectNativeFieldKind kind, uint32_t field) noexcept;

struct ObjectAreaModuleTarget {
    ObjectHandle owner{};
    ObjectNativeFieldKind kind = ObjectNativeFieldKind::area;
    uint8_t field = 0;
    uint8_t slot = 0;
    bool operator==(const ObjectAreaModuleTarget&) const = default;
    auto operator<=>(const ObjectAreaModuleTarget&) const = default;
};

struct ObjectNativeScalarValue {
    bool is_real = false;
    int32_t integer = 0;
    float real = 0.0f;

    bool exact_equals(const ObjectNativeScalarValue& other) const noexcept
    {
        if (is_real != other.is_real) { return false; }
        if (is_real) {
            return std::bit_cast<uint32_t>(real) == std::bit_cast<uint32_t>(other.real);
        }
        return integer == other.integer;
    }
};

struct ObjectAreaModuleAssignment {
    ObjectAreaModuleTarget target;
    ObjectNativeScalarValue expected;
    ObjectNativeScalarValue desired;
};

constexpr size_t object_area_module_slots_limit = 128;
constexpr size_t object_area_module_owners_limit = 16;

// Native Area and Module scalar/fixed-array fields: <=128 distinct slots / <=16
// existing Area or Module owners, matching output span. Captured expected and
// desired values are equal. Invalid targets preserve the entire output.
bool capture_object_area_module_fields(std::span<const ObjectAreaModuleTarget> input,
    std::span<ObjectAreaModuleAssignment> output, std::string& error);

// Fixed owned values, no pointers into object storage. Preparation and
// publication share one exclusive owner-thread interval; no interleaved writers
// or service changes. Publication checks all owners and expectations before any
// write. No allocation during publication.
class PreparedObjectAreaModuleFields {
public:
    PreparedObjectAreaModuleFields() = default;
    PreparedObjectAreaModuleFields(const PreparedObjectAreaModuleFields&) = delete;
    PreparedObjectAreaModuleFields& operator=(const PreparedObjectAreaModuleFields&) = delete;
    PreparedObjectAreaModuleFields(PreparedObjectAreaModuleFields&& other) noexcept;
    PreparedObjectAreaModuleFields& operator=(PreparedObjectAreaModuleFields&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend struct nw::smalls::Runtime;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    friend bool prepare_object_area_module_fields(std::span<const ObjectAreaModuleAssignment>, uint64_t,
        PreparedObjectAreaModuleFields&, std::string&, FieldEditFailure*);
    friend bool publish_object_area_module_fields(PreparedObjectAreaModuleFields&&) noexcept;
    std::array<ObjectAreaModuleAssignment, object_area_module_slots_limit> rows_{};
    size_t count_ = 0;
    uint64_t generation_ = 0;
};

// Same-output preparation is atomic; errors preserve an earlier prepared token
// and all live fields.
bool prepare_object_area_module_fields(std::span<const ObjectAreaModuleAssignment> input,
    uint64_t service_generation, PreparedObjectAreaModuleFields& output,
    std::string& error, FieldEditFailure* failure = nullptr);
bool publish_object_area_module_fields(PreparedObjectAreaModuleFields&& prepared) noexcept;

} // namespace nw

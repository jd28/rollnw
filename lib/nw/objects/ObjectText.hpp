#pragma once

#include "../util/field_edit_failure.hpp"

#include "../i18n/LocString.hpp"
#include "../i18n/TextRef.hpp"
#include "../kernel/Strings.hpp"
#include "../smalls/propset_records.hpp"
#include "../smalls/propset_snapshot.hpp"
#include "../smalls/types.hpp"
#include "InventoryPlacements.hpp"
#include "ObjectGeometryEdits.hpp"
#include "ObjectHandle.hpp"
#include "ObjectSpatialEdits.hpp"
#include "ScalarVariables.hpp"

#include <absl/container/btree_map.h>

#include <span>
#include <string>

namespace nw::smalls {
struct Runtime;
}

namespace nw {

enum class ObjectStringSlot : uint8_t {
    tag,
    comment,
    propset_string,
    propset_resref,
    area_script,
    module_string,
    module_resref,
    module_script,
};
struct ObjectStringTarget {
    ObjectHandle owner{};
    ObjectStringSlot slot = ObjectStringSlot::comment;
    smalls::TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
    bool operator==(const ObjectStringTarget&) const = default;
};
struct ObjectStringAssignment {
    ObjectStringTarget target;
    std::string expected, desired;
    bool operator==(const ObjectStringAssignment&) const = default;
};

// Plain intrinsic strings, never localized translations. Same limits as the
// localized batch below. No permissions, persistence or notifications implied.
bool capture_object_strings(std::span<const ObjectStringTarget> targets,
    std::span<ObjectStringAssignment> output, std::string& error);

// Exclusive kernel owner-thread interval: no other field/index writers or
// object/service lifecycle changes between prepare and publish/discard. Owns
// replacements; borrowed destinations are touched only by a valid publication.
// A changed tag stages one complete index copy. Comments do not copy the index.
class PreparedObjectStrings {
public:
    PreparedObjectStrings() = default;
    ~PreparedObjectStrings() noexcept;
    PreparedObjectStrings(const PreparedObjectStrings&) = delete;
    PreparedObjectStrings& operator=(const PreparedObjectStrings&) = delete;
    PreparedObjectStrings(PreparedObjectStrings&& other) noexcept;
    PreparedObjectStrings& operator=(PreparedObjectStrings&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend class PreparedObjectFields;
    friend bool prepare_object_strings(std::span<const ObjectStringAssignment>, uint64_t, PreparedObjectStrings&, std::string&, FieldEditFailure*);
    friend bool publish_object_strings(PreparedObjectStrings&&) noexcept;
    void publish_unchecked() noexcept;
    void release_roots() noexcept;
    struct Destination {
        ObjectStringSlot slot = ObjectStringSlot::comment;
        InternedString* tag = nullptr;
        String* comment = nullptr;
        Resref* resref = nullptr;
        smalls::PropsetHeader* propset_header = nullptr;
        uint8_t* propset_bytes = nullptr;
        uint32_t propset_field = 0;
        InternedString tag_value;
        String comment_value;
        Resref resref_value;
        smalls::HeapPtr heap_string{};
        uint32_t gc_root_slot = 0;
    };
    uint64_t generation_ = 0;
    std::vector<Destination> destinations_;
    absl::btree_multimap<InternedString, ObjectHandle> tags_;
    bool changed_tags_ = false;
};

// Atomic replacement of output on success. Validation/allocation failures leave
// authored state and the live tag index unchanged; string interning may retain
// unused entries until service teardown. Publication allocates nothing, once.
bool prepare_object_strings(std::span<const ObjectStringAssignment> input,
    uint64_t service_generation, PreparedObjectStrings& output, std::string& error, FieldEditFailure* failure = nullptr);
bool publish_object_strings(PreparedObjectStrings&& prepared) noexcept;

constexpr size_t object_locstring_batch_limit = 128;
constexpr size_t object_locstring_text_limit = 16 * 1024;
constexpr size_t object_locstring_bytes_limit = 1024 * 1024;

// Trusted native storage bindings, never wire identities or permission grants.
// Profile field meanings and labels do not select these locations implicitly.
enum class ObjectTextStorage : uint8_t {
    none,
    object_name,
    area_name,
    module_name,
    module_description,
    propset_text_ref,
    object_tag,
    object_comment,
    propset_string,
    propset_resref,
    area_script,
    module_string,
    module_resref,
    module_script,
};

inline constexpr bool is_plain_text_storage(ObjectTextStorage storage) noexcept
{
    return storage >= ObjectTextStorage::object_tag && storage <= ObjectTextStorage::module_script;
}

inline constexpr bool is_propset_text_storage(ObjectTextStorage storage) noexcept
{
    return storage == ObjectTextStorage::propset_text_ref
        || storage == ObjectTextStorage::propset_string
        || storage == ObjectTextStorage::propset_resref;
}

inline constexpr bool is_native_named_text_storage(ObjectTextStorage storage) noexcept
{
    return storage >= ObjectTextStorage::area_script && storage <= ObjectTextStorage::module_script;
}

inline constexpr bool is_resref_text_storage(ObjectTextStorage storage) noexcept
{
    return storage == ObjectTextStorage::propset_resref
        || storage == ObjectTextStorage::area_script
        || storage == ObjectTextStorage::module_resref
        || storage == ObjectTextStorage::module_script;
}

bool resolve_native_string_field(ObjectTextStorage storage, std::string_view field, uint32_t& index) noexcept;
std::string_view native_string_field_name(ObjectTextStorage storage, uint32_t index) noexcept;
struct ObjectLocStringTarget {
    ObjectHandle object{};
    ObjectTextStorage storage = ObjectTextStorage::none;
    smalls::TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
    bool operator==(const ObjectLocStringTarget&) const = default;
};
enum class ObjectLocStringEditKind : uint8_t { localized_text,
    strref };
struct ObjectLocStringEdit {
    ObjectLocStringTarget target;
    LocString before;
    LocString after;
    ObjectLocStringEditKind kind = ObjectLocStringEditKind::localized_text;
    LanguageID language = LanguageID::english;
    bool feminine = false;
    TextRef before_ref{};
    TextRef after_ref{};
};
enum class ObjectTextStatus : uint8_t { success,
    empty,
    invalid_batch,
    stale_value,
    failed };
struct ObjectTextResult {
    ObjectTextStatus status = ObjectTextStatus::empty;
    uint32_t applied_count = 0;
    std::string diagnostic;
};

// Native selectors, not wire identities or permissions. Presence distinguishes
// an authored empty string from a missing translation. Absent text must be empty.
struct ObjectLocalizedTextSelection {
    ObjectLocStringTarget target;
    LanguageID language = LanguageID::english;
    bool feminine = false;
    bool operator==(const ObjectLocalizedTextSelection&) const = default;
};
struct ObjectLocalizedTextAssignment {
    ObjectLocStringTarget target;
    LanguageID language = LanguageID::english;
    bool feminine = false;
    bool expected_present = false, desired_present = false;
    std::string expected, desired;
    bool operator==(const ObjectLocalizedTextAssignment&) const = default;
};
struct ObjectStrrefAssignment {
    ObjectLocStringTarget target;
    uint32_t expected = UINT32_MAX, desired = UINT32_MAX;
    bool operator==(const ObjectStrrefAssignment&) const = default;
};
struct ObjectTextEffects {
    std::vector<ObjectStringAssignment> intrinsic;
    std::vector<ObjectLocalizedTextAssignment> localized;
    std::vector<ObjectStrrefAssignment> strrefs;
    bool operator==(const ObjectTextEffects&) const = default;
};

// Owns replacements/effects; native destinations and receivers are borrowed for
// one exclusive synchronous owner-thread interval. No writers, GC, object/schema/
// service/catalogue changes or independent preparations may interleave. Same-
// output replacement is atomic. Moving/discarding never dereferences borrows.
class PreparedObjectFields {
public:
    PreparedObjectFields() = default;
    PreparedObjectFields(const PreparedObjectFields&) = delete;
    PreparedObjectFields& operator=(const PreparedObjectFields&) = delete;
    PreparedObjectFields(PreparedObjectFields&& other) noexcept;
    PreparedObjectFields& operator=(PreparedObjectFields&& other) noexcept;
    bool ready() const noexcept { return primitives_.ready(); }
    const ObjectTextEffects& text_effects() const noexcept { return effects_; }

private:
    friend bool capture_object_text_assignments(smalls::Runtime&, kernel::Strings&,
        std::span<const ObjectLocalizedTextSelection>, std::span<const ObjectLocStringTarget>,
        std::span<ObjectLocalizedTextAssignment>, std::span<ObjectStrrefAssignment>, std::string&);
    friend bool prepare_object_fields(smalls::Runtime&, kernel::Strings&, uint64_t,
        const smalls::PropsetFieldBindings&, const smalls::PropsetSnapshot&, const smalls::PropsetSnapshot&,
        std::span<const uint32_t>,
        std::span<const ObjectLocalizedTextAssignment>, std::span<const ObjectStrrefAssignment>, std::span<const ObjectStringAssignment>,
        std::span<const ObjectSpatialAssignment>, PreparedObjectFields&, std::string&, FieldEditFailure*, std::span<const ObjectSpawnAssignment>, std::span<const ObjectVariableAssignments>, std::span<const InventoryPlacementAssignment>, const smalls::PropsetSnapshot&, const smalls::PropsetSnapshot&, const smalls::PropsetRecordBindings*, std::span<const smalls::PropsetRecordAssignment>);
    friend bool publish_object_fields(smalls::Runtime&, kernel::Strings&, PreparedObjectFields&&) noexcept;
    void prepare(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
        const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
        std::span<const uint32_t> elements,
        std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
        std::span<const ObjectStringAssignment> intrinsic, std::span<const ObjectSpatialAssignment> spatial,
        std::string& error, FieldEditFailure& failure, std::span<const ObjectSpawnAssignment> spawns, std::span<const ObjectVariableAssignments> variables, std::span<const InventoryPlacementAssignment> placements,
        const smalls::PropsetSnapshot& expected_arrays, const smalls::PropsetSnapshot& desired_arrays, const smalls::PropsetRecordBindings* record_bindings, std::span<const smalls::PropsetRecordAssignment> records);
    bool can_publish(smalls::Runtime& runtime, kernel::Strings& strings) const noexcept;
    void publish_unchecked(smalls::Runtime& runtime, kernel::Strings& strings) noexcept;
    struct Direct {
        LocString* destination = nullptr;
        LocString value;
    };
    struct Reference {
        smalls::PropsetHeader* header = nullptr;
        uint8_t* destination = nullptr;
        uint32_t field = 0;
        TextRef value;
    };
    struct ResolvedText {
        const LocString* authored = nullptr; // Null denotes an unset TextRef.
        LocString* direct = nullptr;
        Reference reference;
        TextRef source;
    };
    static ResolvedText resolve_text(smalls::Runtime& runtime, kernel::Strings& strings, const ObjectLocStringTarget& target);
    PreparedObjectStrings intrinsic_;
    PreparedObjectSpatialFields spatial_;
    PreparedObjectSpawnPoints spawns_;
    PreparedObjectVariables variables_;
    PreparedInventoryPlacements placements_;
    smalls::PreparedPropsetFields primitives_;
    smalls::PreparedPropsetArrays arrays_, records_;
    kernel::PreparedTextRefs references_;
    ObjectTextEffects effects_;
    std::vector<Direct> direct_;
    std::vector<Reference> refs_;
    const smalls::Runtime* runtime_ = nullptr;
    const kernel::Strings* strings_ = nullptr;
    uint64_t generation_ = 0;
};

// <=128 unique combined selectors, <=16 full owners and exactly sized outputs.
// Validates each grouped full source within 1 MiB before selected byte copies;
// each selected side is <=1 MiB, strict UTF-8/no NUL and <=16 KiB/value. Resolves
// existing checked native storage once per target; no whole LocString copy, VM
// Value allocation, component creation or catalogue mutation. Outputs own current
// expected==desired values/presence. Failure preserves the complete output batch.
bool capture_object_text_assignments(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const ObjectLocalizedTextSelection> localized, std::span<const ObjectLocStringTarget> strrefs,
    std::span<ObjectLocalizedTextAssignment> localized_output, std::span<ObjectStrrefAssignment> strref_output,
    std::string& error);

// <=128 combined locale/StrRef selectors and <=16 owners across both partitions.
// Primitive ranges keep their existing bounds. Text is strict UTF-8/no NUL,
// <=16 KiB/value; selected values and grouped full text each have a 1 MiB/side
// owned budget. Group once by full native target; preserve unselected authored
// variants and runtime overrides. No-op selectors produce no effect/reference.
// Current primitive bindings are required even for empty primitives. Failure
// preserves prior prepared output/native state/catalogue/quota; capacity may grow.
bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    PreparedObjectFields& output, std::string& error, FieldEditFailure* failure = nullptr);
// Indexed primitives use the same mixed preparation/publication and owner bound;
// see Runtime::prepare_propset_fields. Empty indices retain contiguous behavior.
bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const uint32_t> elements,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    std::span<const ObjectStringAssignment> intrinsic, PreparedObjectFields& output, std::string& error, FieldEditFailure* failure = nullptr);
// Spatial slots join the same atomic preparation and combined 16-owner bound.
// Existing nonspatial overloads delegate here with an empty spatial span.
// Optional spawn, ability loadouts, primitive and record arrays share owner bounds and atomic publication.
// Whole arrays cannot overlap element selections; combined primitive rows <=128
// and combined before/after values <=16384 when whole arrays are present.
bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const uint32_t> elements,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    std::span<const ObjectStringAssignment> intrinsic, std::span<const ObjectSpatialAssignment> spatial,
    PreparedObjectFields& output, std::string& error, FieldEditFailure* failure = nullptr,
    std::span<const ObjectSpawnAssignment> spawns = {}, std::span<const ObjectVariableAssignments> variables = {},
    std::span<const InventoryPlacementAssignment> placements = {},
    const smalls::PropsetSnapshot& expected_arrays = {}, const smalls::PropsetSnapshot& desired_arrays = {},
    const smalls::PropsetRecordBindings* record_bindings = nullptr, std::span<const smalls::PropsetRecordAssignment> records = {});
// Checks all live receivers before any mutation. Consumes once without fallible
// publication; effects remain owned and inspectable after consumption.
bool publish_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, PreparedObjectFields&& prepared) noexcept;

// Active kernel owner-thread only. 0..128 targets, equally sized output slots;
// repeated reads are allowed. Copies authored values without runtime overrides,
// component creation or retained native borrows. Zero TextRef is empty; a stale
// nonzero reference rejects. Any failure preserves all caller-owned outputs.
bool read_object_locstrings(smalls::Runtime& runtime,
    std::span<const ObjectLocStringTarget> targets, std::span<LocString> output,
    std::string& error);

// 0..128 unique targets across live native owners, current local bindings and
// the captured kernel service generation. Empty returns empty without mutation.
// The whole batch validates exact expected authored values and selected locale/
// strref scope before interning refs or changing objects. Native LocString data
// is caller-admitted; untrusted wire size/UTF-8/grant checks belong upstream.
// Success retains stable TextRefs in the rows for reverse application. Invalid
// or stale input changes no native field. Unexpected publication failure attempts
// reversal and returns failed; callers must not treat failure as durable rollback
// or saved state. No notifications, UI history, persistence or profile policy.
ObjectTextResult apply_object_locstrings(smalls::Runtime& runtime,
    std::span<ObjectLocStringEdit> edits, bool reverse, uint64_t service_generation);

} // namespace nw

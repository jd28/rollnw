#pragma once

#include "object_details_protocol.hpp"
#include "object_locstring.hpp"
#include "smalls_property_tree.hpp"

#include <nw/i18n/LocString.hpp>
#include <nw/objects/CreatureClasses.hpp>
#include <nw/objects/ObjectInspection.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nw::smalls {
struct Runtime;
}

namespace nw::toolset {

enum class CreaturePropertyGroupStatus : uint8_t {
    empty,
    ready,
    invalid_data,
};

struct CreaturePropertyGroupSnapshot {
    CreaturePropertyGroupStatus status = CreaturePropertyGroupStatus::empty;
    std::vector<PropertyFieldGroup> groups;
    std::string text;
    std::string diagnostic;

    [[nodiscard]] std::string_view text_view(PropertyTextSlice slice) const noexcept;
};

// Creature property presentation metadata is stable module data. Build it once
// after nwn1.creature is loaded, then reuse the copied rows for every object.
void build_creature_property_groups(
    smalls::Runtime& runtime, CreaturePropertyGroupSnapshot& output);

enum class ObjectDetailsRowKind : uint8_t {
    section,
    value,
};

struct ObjectDetailsRow {
    ObjectDetailsRowKind kind = ObjectDetailsRowKind::value;
    ObjectDetailsEditorKind editor = ObjectDetailsEditorKind::read_only;
    smalls::TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
    int32_t element_index = -1;
    int32_t edit_value = 0;
    int32_t edit_min = 0;
    int32_t edit_max = 0;
    ObjectTextStorage locstring_storage = ObjectTextStorage::none;
    PropertyTextSlice label;
    PropertyTextSlice value;
    // Received profile key, scoped to this external snapshot's metadata/lifetime.
    // Zero on headings, non-text and native rows; never a local storage offset.
    int32_t authored_field = 0;
    // Optional profile-declared assignment name in the snapshot's text buffer.
    // Selection metadata only; neither a native destination nor permission.
    PropertyTextSlice authored_assignment;
    uint32_t authored_schema = 0, authored_member = 0; // Received manifest IDs, never native offsets.
    uint32_t authored_choice_source = 0;
    int32_t authored_choice_property = 0;
    float edit_real = 0.0f;
    bool authored_dynamic_array = false;
};

struct CreatureClassPresentationRow {
    int32_t slot = -1;
    int32_t level = 0;
    int32_t minimum_level = 0;
    int32_t maximum_level = 0;
    PropertyTextSlice label;
    PropertyTextSlice value; // Verbatim server-produced display for read-only rows.
    int32_t class_id = -1;
    uint32_t authored_schema = 0, authored_level_field = 0, authored_identity_field = 0;
    bool level_editable = false;
    bool removable = false;
    uint32_t choice_source = 0;
    int32_t choice_property = 0, choice_current = 0;
};

enum class ObjectDetailsStatus : uint8_t {
    empty,
    ready,
    invalid_object,
    invalid_data,
};

struct ObjectCommentSnapshot {
    bool present = false;
    bool editable = false;
    PropertyTextSlice label;
    PropertyTextSlice value;
    PropertyTextSlice authored_assignment;
};

struct ObjectDetailsSnapshot {
    ObjectHandle object{};
    ObjectDetailsStatus status = ObjectDetailsStatus::empty;
    std::vector<ObjectDetailsRow> rows;
    ObjectCommentSnapshot comment;
    std::string text;
    std::string diagnostic;
    // Received display values have no native object/propset ownership, even when
    // the handle bits collide with a local object. Native builders reset this.
    bool external = false;

    [[nodiscard]] std::string_view text_view(PropertyTextSlice slice) const noexcept;
};

// Adapts owned remote inspection rows into the existing presentation. No local
// object lookup, propset metadata or edit routes. Invalid batches preserve output.
bool build_inspection_details(std::span<const ObjectInspection> input,
    std::span<ObjectDetailsSnapshot> output, std::string& error);

struct ObjectDetailsValueEdit {
    ObjectHandle object{};
    ObjectDetailsEditorKind editor = ObjectDetailsEditorKind::read_only;
    smalls::TypeID propset_type{};
    uint32_t field_index = UINT32_MAX;
    int32_t element_index = -1;
    int32_t before = 0;
    int32_t after = 0;
    std::string label;
};

struct ObjectDetailsLocStringEdit {
    ObjectLocStringTarget target;
    LocString before;
    LocString after;
    LanguageID language = LanguageID::english;
    bool feminine = false;
    bool strref = false;
};

struct ObjectDetailsSoundPositionEdit {
    ObjectHandle object{};
    smalls::TypeID propset_type{};
    uint32_t positional_field_index = UINT32_MAX;
    uint32_t random_position_field_index = UINT32_MAX;
    int32_t positional_before = 0;
    int32_t positional_after = 0;
    int32_t random_position_before = 0;
    int32_t random_position_after = 0;
    std::string label;
};

// The selected object is a toolset singleton, but Smalls produces its Details
// rows as one bounded batch for a linear partition into UI storage.
void build_object_details(smalls::Runtime& runtime,
    ObjectHandle active_object,
    ObjectDetailsSnapshot& output,
    LanguageID toolset_language = LanguageID::english);

// Display priority is TLK strref, authored toolset language, then the first
// nonempty authored entry in storage order. Empty input yields an empty value.
[[nodiscard]] std::string locstring_resting_value(
    const LocString& value, LanguageID toolset_language);

// The selected field is a UI singleton. Validate its rebuilt row and authored
// language value, then return complete LocStrings for exact undo/redo.
[[nodiscard]] std::optional<ObjectDetailsLocStringEdit>
prepare_object_details_locstring_text_edit(smalls::Runtime& runtime,
    ObjectHandle object,
    uint32_t row_index,
    std::string_view expected,
    std::string_view desired,
    std::string& diagnostic,
    LanguageID language = LanguageID::english,
    bool feminine = false);
[[nodiscard]] std::optional<ObjectDetailsLocStringEdit>
prepare_object_details_locstring_strref_edit(smalls::Runtime& runtime,
    ObjectHandle object,
    uint32_t row_index,
    uint32_t expected,
    uint32_t desired,
    std::string& diagnostic);

// The Character Sheet is a read-only Creature presentation. Smalls produces
// the complete derived-value batch; C++ copies and validates it for the UI.
void build_creature_sheet(smalls::Runtime& runtime,
    ObjectHandle active_object,
    ObjectDetailsSnapshot& output);

// Row indices are opaque UI tokens. Rebuild the bounded row batch and validate
// current SmallS policy before returning concrete propset metadata.
[[nodiscard]] std::optional<ObjectDetailsValueEdit>
prepare_object_details_boolean_edit(smalls::Runtime& runtime,
    ObjectHandle object,
    uint32_t row_index,
    int32_t expected,
    bool assigned,
    std::string& diagnostic);

// Integer ranges are inclusive policy supplied by SmallS. Values outside the
// range are rejected; the editor never silently clamps persisted data.
[[nodiscard]] std::optional<ObjectDetailsValueEdit>
prepare_object_details_integer_edit(smalls::Runtime& runtime,
    ObjectHandle object,
    uint32_t row_index,
    int32_t expected,
    int32_t desired,
    std::string& diagnostic);

// Sound placement is one three-state UI value backed by NWN's two historical
// integer fields. The returned row carries both field changes for one atomic
// undoable edit.
[[nodiscard]] std::optional<ObjectDetailsSoundPositionEdit>
prepare_object_details_sound_position_edit(smalls::Runtime& runtime,
    ObjectHandle object,
    uint32_t row_index,
    int32_t expected,
    int32_t desired,
    std::string& diagnostic);

// NWN stores Sound volume on the inclusive 0..127 range. The workbench uses
// eleven human-facing positions, 0..10. Invalid inputs are rejected at this
// protocol boundary; valid UI values project to an exact uint8 payload.
[[nodiscard]] std::optional<int32_t>
sound_volume_editor_value(int32_t stored_value) noexcept;
[[nodiscard]] std::optional<uint8_t>
sound_volume_storage_value(int32_t editor_value) noexcept;

struct CreatureClassPresentationSnapshot {
    ObjectHandle object{};
    ObjectDetailsStatus status = ObjectDetailsStatus::empty;
    std::vector<CreatureClassPresentationRow> rows;
    std::vector<CreatureClassPresentationRow> available_slots;
    std::string text;
    std::string diagnostic;
    bool read_only = false;

    [[nodiscard]] std::string_view text_view(PropertyTextSlice slice) const noexcept;
};

// Numeric state may come from another process; no native owner lookup during
// presentation. Selected local profile supplies labels/bounds. Atomic owned
// outputs; caller correlates source sequence and resource/profile generation.
bool build_creature_class_presentations(smalls::Runtime& runtime,
    std::span<const CreatureClassState> input,
    std::span<CreatureClassPresentationSnapshot> output, std::string& error);
// Caller selects/correlates the profile's progression view. No Runtime, rules or
// native lookup. One group is representable by this widget; mixed groups reject.
// Values remain text and rows carry no edit slots. Atomic owned batch outputs.
bool build_readonly_class_presentations(std::span<const NamedInspection> input,
    std::span<CreatureClassPresentationSnapshot> output, std::string& error);
// Local UI compatibility wrapper over the same capture/presentation batch path.
void build_creature_class_presentation(smalls::Runtime& runtime,
    ObjectHandle active_object,
    CreatureClassPresentationSnapshot& output);

} // namespace nw::toolset

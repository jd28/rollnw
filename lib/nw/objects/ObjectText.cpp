#include "ObjectText.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/Strings.hpp"
#include "../smalls/PropsetPool.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"
#include "Area.hpp"
#include "Module.hpp"
#include "ObjectManager.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <type_traits>
#include <utility>

namespace nw {
namespace {

constexpr std::array<std::string_view, 4> kAreaScriptNames{
    "on_enter", "on_exit", "on_heartbeat", "on_user_defined"};

constexpr std::array<std::string_view, 2> kModuleStringNames{
    "min_game_version", "tlk"};

constexpr std::array<std::string_view, 2> kModuleResrefNames{
    "entry_area", "start_movie"};

constexpr std::array<std::string_view, 18> kModuleScriptNames{
    "on_client_enter", "on_client_leave", "on_cutsnabort", "on_heartbeat",
    "on_item_acquire", "on_item_activate", "on_item_unaquire", "on_load",
    "on_player_chat", "on_player_death", "on_player_dying", "on_player_equip",
    "on_player_level_up", "on_player_rest", "on_player_uneqiup", "on_spawnbtndn",
    "on_start", "on_user_defined"};

Resref* resolve_area_script_ptr(Area& area, uint32_t field_index) noexcept
{
    switch (field_index) {
    case 0:
        return &area.scripts.on_enter;
    case 1:
        return &area.scripts.on_exit;
    case 2:
        return &area.scripts.on_heartbeat;
    case 3:
        return &area.scripts.on_user_defined;
    default:
        return nullptr;
    }
}

String* resolve_module_string_ptr(Module& mod, uint32_t field_index) noexcept
{
    switch (field_index) {
    case 0:
        return &mod.min_game_version;
    case 1:
        return &mod.tlk;
    default:
        return nullptr;
    }
}

Resref* resolve_module_resref_ptr(Module& mod, uint32_t field_index) noexcept
{
    switch (field_index) {
    case 0:
        return &mod.entry_area;
    case 1:
        return &mod.start_movie;
    default:
        return nullptr;
    }
}

Resref* resolve_module_script_ptr(Module& mod, uint32_t field_index) noexcept
{
    switch (field_index) {
    case 0:
        return &mod.scripts.on_client_enter;
    case 1:
        return &mod.scripts.on_client_leave;
    case 2:
        return &mod.scripts.on_cutsnabort;
    case 3:
        return &mod.scripts.on_heartbeat;
    case 4:
        return &mod.scripts.on_item_acquire;
    case 5:
        return &mod.scripts.on_item_activate;
    case 6:
        return &mod.scripts.on_item_unaquire;
    case 7:
        return &mod.scripts.on_load;
    case 8:
        return &mod.scripts.on_player_chat;
    case 9:
        return &mod.scripts.on_player_death;
    case 10:
        return &mod.scripts.on_player_dying;
    case 11:
        return &mod.scripts.on_player_equip;
    case 12:
        return &mod.scripts.on_player_level_up;
    case 13:
        return &mod.scripts.on_player_rest;
    case 14:
        return &mod.scripts.on_player_uneqiup;
    case 15:
        return &mod.scripts.on_spawnbtndn;
    case 16:
        return &mod.scripts.on_start;
    case 17:
        return &mod.scripts.on_user_defined;
    default:
        return nullptr;
    }
}

struct ResolvedPropsetStringField {
    smalls::PropsetHeader* header = nullptr;
    uint8_t* bytes = nullptr;
    uint32_t field_index = 0;
};

ResolvedPropsetStringField resolve_propset_string_field(const ObjectStringTarget& target)
{
    auto& runtime = kernel::runtime();
    const auto* definition = runtime.get_struct_def(target.propset_type);
    require_with_context(definition && definition->is_propset && definition->fields
            && target.field_index < definition->field_count,
        "Invalid propset string/ResRef field metadata");
    const auto& member = definition->fields[target.field_index];
    require_with_context(!member.is_object_component_array, "Propset string/ResRef field cannot be an array");
    if (target.slot == ObjectStringSlot::propset_string) {
        require_with_context(member.type_id == runtime.string_type()
                && member.offset % alignof(smalls::HeapPtr) == 0
                && uint64_t{member.offset} + sizeof(smalls::HeapPtr) <= definition->size,
            "Propset string field layout is incompatible");
    } else {
        const auto resref_type = runtime.type_id("core.types.ResRef", false);
        const auto* value = runtime.get_type(resref_type);
        require_with_context(member.type_id == resref_type && value
                && runtime.is_native_value_type(resref_type)
                && value->size == sizeof(Resref) && value->alignment == alignof(Resref)
                && member.offset % alignof(Resref) == 0
                && uint64_t{member.offset} + sizeof(Resref) <= definition->size,
            "Propset ResRef field layout is incompatible");
    }
    const auto propset = runtime.find_propset_ref(target.propset_type, target.owner);
    require_with_context(propset.storage == smalls::ValueStorage::propset && propset.data.propset_ptr != nullptr,
        "Propset string/ResRef component is absent");
    auto* header = reinterpret_cast<smalls::PropsetHeader*>(propset.data.propset_ptr);
    auto* bytes = propset.data.propset_ptr + sizeof(smalls::PropsetHeader) + member.offset;
    return {header, bytes, target.field_index};
}

StringView intrinsic_string(const ObjectStringTarget& target)
{
    auto* object = kernel::objects().get_object_base(target.owner);
    require_with_context(object && object->handle() == target.owner, "Invalid intrinsic string owner");
    switch (target.slot) {
    case ObjectStringSlot::tag:
        return object->tag.view();
    case ObjectStringSlot::comment:
        require_with_context(target.owner.type != ObjectType::module, "Module has no authored comment field");
        return object->comment;
    case ObjectStringSlot::propset_string: {
        const auto resolved = resolve_propset_string_field(target);
        smalls::HeapPtr ptr{};
        std::memcpy(&ptr, resolved.bytes, sizeof(ptr));
        return ptr.value ? kernel::runtime().get_string_view(ptr) : StringView{};
    }
    case ObjectStringSlot::propset_resref: {
        const auto resolved = resolve_propset_string_field(target);
        const auto* resref = reinterpret_cast<const Resref*>(resolved.bytes);
        return resref->view();
    }
    case ObjectStringSlot::area_script: {
        auto* area = object->as_area();
        require_with_context(area != nullptr, "Area script target requires an Area owner");
        const auto* ptr = resolve_area_script_ptr(*area, target.field_index);
        require_with_context(ptr != nullptr, "Invalid Area script field index");
        return ptr->view();
    }
    case ObjectStringSlot::module_string: {
        auto* mod = object->as_module();
        require_with_context(mod != nullptr, "Module string target requires a Module owner");
        const auto* ptr = resolve_module_string_ptr(*mod, target.field_index);
        if (!ptr) {
            require_with_context(false, "Invalid Module string field index");
            return {};
        }
        return *ptr;
    }
    case ObjectStringSlot::module_resref: {
        auto* mod = object->as_module();
        require_with_context(mod != nullptr, "Module ResRef target requires a Module owner");
        const auto* ptr = resolve_module_resref_ptr(*mod, target.field_index);
        require_with_context(ptr != nullptr, "Invalid Module ResRef field index");
        return ptr->view();
    }
    case ObjectStringSlot::module_script: {
        auto* mod = object->as_module();
        require_with_context(mod != nullptr, "Module script target requires a Module owner");
        const auto* ptr = resolve_module_script_ptr(*mod, target.field_index);
        require_with_context(ptr != nullptr, "Invalid Module script field index");
        return ptr->view();
    }
    }
    require_with_context(false, "Invalid intrinsic string slot");
    return {};
}

bool is_resref_slot(ObjectStringSlot slot) noexcept
{
    return slot == ObjectStringSlot::propset_resref
        || slot == ObjectStringSlot::area_script
        || slot == ObjectStringSlot::module_resref
        || slot == ObjectStringSlot::module_script;
}

void check_resref_value(std::string_view text)
{
    constexpr size_t authored_resref_limit = 16;
    require_with_context(text.size() <= authored_resref_limit, "Resource reference exceeds 16 bytes");
    const Resref value{text};
    require_with_context(value.view() == text, "Resource reference must be canonical lowercase (max 16 chars)");
}

void check_intrinsic_string(std::string_view text, size_t& bytes)
{
    require_with_context(text.size() <= object_locstring_text_limit && text.find('\0') == text.npos
            && string::valid_utf8(text),
        "Intrinsic string requires valid UTF-8 without NUL and at most 16 KiB");
    require_with_context(text.size() <= object_locstring_bytes_limit - bytes, "Intrinsic strings exceed 1 MiB");
    bytes += text.size();
}

void check_intrinsic_targets(std::span<const ObjectStringTarget> targets)
{
    require_with_context(targets.size() <= object_locstring_batch_limit, "Intrinsic strings exceed 128 slots");
    std::array<ObjectHandle, 16> owners{};
    size_t count = 0;
    for (size_t i = 0; i < targets.size(); ++i) {
        ERRARE("[objects/strings] row={} owner={} slot={}", i, targets[i].owner.to_ull(), int(targets[i].slot));
        (void)intrinsic_string(targets[i]);
        require_with_context(std::ranges::find(targets.first(i), targets[i]) == targets.first(i).end(),
            "Duplicate intrinsic string slot");
        const auto used = std::span{owners}.first(count);
        if (std::ranges::find(used, targets[i].owner) == used.end()) {
            require_with_context(count < owners.size(), "Intrinsic strings exceed 16 owners");
            owners[count++] = targets[i].owner;
        }
    }
}
} // namespace

bool resolve_native_string_field(ObjectTextStorage storage, std::string_view field, uint32_t& index) noexcept
{
    const auto lookup = [&](std::span<const std::string_view> names) {
        const auto found = std::ranges::find(names, field);
        if (found == names.end()) { return false; }
        index = static_cast<uint32_t>(found - names.begin());
        return true;
    };
    switch (storage) {
    case ObjectTextStorage::area_script:
        return lookup(kAreaScriptNames);
    case ObjectTextStorage::module_string:
        return lookup(kModuleStringNames);
    case ObjectTextStorage::module_resref:
        return lookup(kModuleResrefNames);
    case ObjectTextStorage::module_script:
        return lookup(kModuleScriptNames);
    default:
        return false;
    }
}

std::string_view native_string_field_name(ObjectTextStorage storage, uint32_t index) noexcept
{
    const auto lookup = [&](std::span<const std::string_view> names) -> std::string_view {
        return index < names.size() ? names[index] : std::string_view{};
    };
    switch (storage) {
    case ObjectTextStorage::area_script:
        return lookup(kAreaScriptNames);
    case ObjectTextStorage::module_string:
        return lookup(kModuleStringNames);
    case ObjectTextStorage::module_resref:
        return lookup(kModuleResrefNames);
    case ObjectTextStorage::module_script:
        return lookup(kModuleScriptNames);
    default:
        return {};
    }
}

bool capture_object_strings(std::span<const ObjectStringTarget> targets,
    std::span<ObjectStringAssignment> output, std::string& error)
{
    ERRARE("[objects/strings] capture rows={}", targets.size());
    try {
        require_with_context(targets.size() == output.size(), "Intrinsic string output capacity mismatch");
        check_intrinsic_targets(targets);
        size_t bytes = targets.size() * sizeof(ObjectStringAssignment);
        // Validate all borrowed strings before copying any payload.
        for (const auto& target : targets) {
            const auto value = intrinsic_string(target);
            check_intrinsic_string(value, bytes);
            check_intrinsic_string(value, bytes);
        }
        std::vector<ObjectStringAssignment> staged;
        staged.reserve(targets.size());
        for (const auto& target : targets) {
            const auto value = intrinsic_string(target);
            staged.push_back({target, std::string{value}, std::string{value}});
        }
        std::move(staged.begin(), staged.end(), output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedObjectStrings::~PreparedObjectStrings() noexcept
{
    release_roots();
}

void PreparedObjectStrings::release_roots() noexcept
{
    if (generation_ != 0 && generation_ == kernel::services().generation()) {
        if (auto* rt = kernel::services().get_mut<smalls::Runtime>()) {
            for (auto& row : destinations_) {
                if (row.gc_root_slot != 0) {
                    rt->unpin_root(row.gc_root_slot);
                    row.gc_root_slot = 0;
                }
            }
        }
    }
}

PreparedObjectStrings::PreparedObjectStrings(PreparedObjectStrings&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectStrings& PreparedObjectStrings::operator=(PreparedObjectStrings&& other) noexcept
{
    if (this != &other) {
        release_roots();
        generation_ = std::exchange(other.generation_, 0);
        destinations_ = std::move(other.destinations_);
        other.destinations_.clear();
        tags_.swap(other.tags_);
        other.tags_.clear();
        changed_tags_ = std::exchange(other.changed_tags_, false);
    }
    return *this;
}

bool prepare_object_strings(std::span<const ObjectStringAssignment> input,
    uint64_t service_generation, PreparedObjectStrings& output, std::string& error, FieldEditFailure* failure)
{
    ERRARE("[objects/strings] prepare rows={} generation={}", input.size(), service_generation);
    FieldEditFailure reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(),
            "Stale intrinsic string service generation");
        require_with_context(input.size() <= object_locstring_batch_limit, "Intrinsic strings exceed 128 slots");
        std::array<ObjectStringTarget, object_locstring_batch_limit> targets;
        for (size_t i = 0; i < input.size(); ++i) {
            targets[i] = input[i].target;
        }
        check_intrinsic_targets(std::span{targets}.first(input.size()));
        size_t bytes = input.size() * sizeof(ObjectStringAssignment);
        bool changed_tags = false;
        for (const auto& row : input) {
            ERRARE("[objects/strings] owner={} slot={}", row.target.owner.to_ull(), int(row.target.slot));
            check_intrinsic_string(row.expected, bytes);
            check_intrinsic_string(row.desired, bytes);
            if (is_resref_slot(row.target.slot)) {
                check_resref_value(row.expected);
                check_resref_value(row.desired);
            }
            reason = FieldEditFailure::value_changed;
            require_with_context(intrinsic_string(row.target) == row.expected, "Intrinsic string expected value changed");
            reason = FieldEditFailure::unavailable;
            changed_tags |= row.target.slot == ObjectStringSlot::tag && row.expected != row.desired;
        }
        PreparedObjectStrings staged;
        staged.generation_ = service_generation;
        staged.destinations_.reserve(input.size());
        if (changed_tags) { staged.tags_ = kernel::objects().object_tag_map_; }
        auto& runtime = kernel::runtime();
        for (const auto& row : input) {
            if (row.expected == row.desired) { continue; }
            auto* object = kernel::objects().get_object_base(row.target.owner);
            PreparedObjectStrings::Destination destination;
            destination.slot = row.target.slot;
            switch (row.target.slot) {
            case ObjectStringSlot::comment:
                destination.comment = &object->comment;
                destination.comment_value.assign(row.desired);
                break;
            case ObjectStringSlot::tag: {
                destination.tag = &object->tag;
                destination.tag_value = row.desired.empty() ? InternedString{} : kernel::strings().intern(row.desired);
                const auto range = staged.tags_.equal_range(object->tag);
                // Btree erasure invalidates iterators; use the returned iterator
                // and key comparison instead of retaining equal_range's end.
                auto it = range.first;
                while (it != staged.tags_.end() && it->first == object->tag) {
                    if (it->second == row.target.owner) {
                        it = staged.tags_.erase(it);
                    } else {
                        ++it;
                    }
                }
                if (destination.tag_value) { staged.tags_.insert({destination.tag_value, row.target.owner}); }
                break;
            }
            case ObjectStringSlot::propset_string: {
                const auto resolved = resolve_propset_string_field(row.target);
                destination.propset_header = resolved.header;
                destination.propset_bytes = resolved.bytes;
                destination.propset_field = resolved.field_index;
                destination.heap_string = runtime.alloc_string(row.desired);
                require_with_context(destination.heap_string.value != 0, "Failed to allocate propset string");
                destination.gc_root_slot = runtime.pin_root(destination.heap_string);
                break;
            }
            case ObjectStringSlot::propset_resref: {
                const auto resolved = resolve_propset_string_field(row.target);
                destination.propset_header = resolved.header;
                destination.propset_bytes = resolved.bytes;
                destination.propset_field = resolved.field_index;
                destination.resref_value = Resref{row.desired};
                break;
            }
            case ObjectStringSlot::area_script: {
                auto* area = object->as_area();
                require_with_context(area != nullptr, "Area script destination requires Area owner");
                destination.resref = resolve_area_script_ptr(*area, row.target.field_index);
                require_with_context(destination.resref != nullptr, "Invalid Area script field");
                destination.resref_value = Resref{row.desired};
                break;
            }
            case ObjectStringSlot::module_string: {
                auto* mod = object->as_module();
                require_with_context(mod != nullptr, "Module string destination requires Module owner");
                destination.comment = resolve_module_string_ptr(*mod, row.target.field_index);
                require_with_context(destination.comment != nullptr, "Invalid Module string field");
                destination.comment_value.assign(row.desired);
                break;
            }
            case ObjectStringSlot::module_resref: {
                auto* mod = object->as_module();
                require_with_context(mod != nullptr, "Module ResRef destination requires Module owner");
                destination.resref = resolve_module_resref_ptr(*mod, row.target.field_index);
                require_with_context(destination.resref != nullptr, "Invalid Module ResRef field");
                destination.resref_value = Resref{row.desired};
                break;
            }
            case ObjectStringSlot::module_script: {
                auto* mod = object->as_module();
                require_with_context(mod != nullptr, "Module script destination requires Module owner");
                destination.resref = resolve_module_script_ptr(*mod, row.target.field_index);
                require_with_context(destination.resref != nullptr, "Invalid Module script field");
                destination.resref_value = Resref{row.desired};
                break;
            }
            }
            staged.destinations_.push_back(std::move(destination));
        }
        staged.changed_tags_ = changed_tags;
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        if (failure) { *failure = FieldEditFailure::none; }
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = FieldEditFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

void PreparedObjectStrings::publish_unchecked() noexcept
{
    for (auto& row : destinations_) {
        switch (row.slot) {
        case ObjectStringSlot::comment:
        case ObjectStringSlot::module_string:
            row.comment->swap(row.comment_value);
            break;
        case ObjectStringSlot::tag:
            *row.tag = row.tag_value;
            break;
        case ObjectStringSlot::propset_string:
            std::memcpy(row.propset_bytes, &row.heap_string, sizeof(row.heap_string));
            if (row.heap_string.value != 0) {
                row.propset_header->flags |= smalls::PropsetHeader::HDR_HAS_LIVE_HEAP_REFS;
            }
            kernel::runtime().propsets_->mark_entry_dirty(row.propset_header, row.propset_field, true);
            break;
        case ObjectStringSlot::propset_resref:
            std::memcpy(row.propset_bytes, &row.resref_value, sizeof(row.resref_value));
            kernel::runtime().propsets_->mark_entry_dirty(row.propset_header, row.propset_field, false);
            break;
        case ObjectStringSlot::area_script:
        case ObjectStringSlot::module_resref:
        case ObjectStringSlot::module_script:
            *row.resref = row.resref_value;
            break;
        }
    }
    if (changed_tags_) { kernel::objects().object_tag_map_.swap(tags_); }
    release_roots();
    generation_ = 0;
}

bool publish_object_strings(PreparedObjectStrings&& prepared) noexcept
{
    if (!prepared.ready() || prepared.generation_ != kernel::services().generation()) { return false; }
    prepared.publish_unchecked();
    return true;
}

namespace {
static_assert(std::is_nothrow_move_assignable_v<LocString>);

void charge_text(size_t& bytes, size_t additional)
{
    require_with_context(additional <= object_locstring_bytes_limit - bytes, "Localized text exceeds 1 MiB owned storage");
    bytes += additional;
}

void validate_variant(LanguageID language, bool feminine)
{
    require_with_context(!Language::to_string(language).empty()
            && (!feminine || Language::has_feminine(language)),
        "Localized-string language or feminine variant is unsupported");
}

void validate_selected_text(std::string_view value)
{
    require_with_context(value.size() <= object_locstring_text_limit && value.find('\0') == value.npos
            && string::valid_utf8(value),
        "Localized text requires valid UTF-8 without NUL and at most 16 KiB");
}

void validate_authored_text(const LocString& value, size_t& bytes)
{
    charge_text(bytes, sizeof(LocString));
    charge_text(bytes, value.retained_bytes());
    std::optional<uint32_t> previous;
    for (const auto& [id, text] : value) {
        const auto [language, feminine] = Language::to_base_id(id);
        ERRARE("[objects/text] retained variant={} bytes={}", id, text.size());
        require_with_context(!Language::to_string(language).empty()
                && Language::to_runtime_id(language, feminine) == id,
            "Retained localized variant is unsupported or noncanonical");
        require_with_context(!previous || *previous < id, "Retained localized variants must be sorted and unique");
        validate_selected_text(text);
        previous = id;
    }
}

void set_diagnostic(std::string* diagnostic, std::string_view value)
{
    if (diagnostic) { diagnostic->assign(error_with_context(value)); }
}

std::optional<TextRef> read_propset_text_ref(smalls::Runtime& runtime,
    const ObjectLocStringTarget& target, std::string* diagnostic)
{
    const auto* definition = runtime.get_struct_def(target.propset_type);
    if (!definition || !definition->is_propset
        || target.field_index >= definition->field_count) {
        set_diagnostic(diagnostic, "Localized-string propset target is invalid");
        return std::nullopt;
    }
    const auto& field = definition->fields[target.field_index];
    if (field.is_object_component_array
        || field.type_id != runtime.type_id("core.types.TextRef", false)) {
        set_diagnostic(diagnostic, "Localized-string propset field is not a TextRef");
        return std::nullopt;
    }
    const auto propset = runtime.find_propset_ref(
        target.propset_type, target.object);
    if (propset.storage != smalls::ValueStorage::propset) {
        set_diagnostic(diagnostic, "Localized-string propset is unavailable");
        return std::nullopt;
    }
    auto value = runtime.read_struct_value_field(
        propset, definition, target.field_index);
    auto* reference = static_cast<TextRef*>(runtime.get_value_data_ptr(value));
    if (!reference) {
        set_diagnostic(diagnostic, "Localized-string TextRef is unavailable");
        return std::nullopt;
    }
    return *reference;
}

std::optional<LocString> read_text(smalls::Runtime& runtime,
    const ObjectLocStringTarget& target, std::string* diagnostic)
{
    if (diagnostic) { diagnostic->clear(); }
    auto* base = kernel::objects().get_object_base(target.object);
    if (!base || base->handle() != target.object) {
        set_diagnostic(diagnostic, "Localized-string target is no longer live");
        return std::nullopt;
    }

    if (target.storage != ObjectTextStorage::propset_text_ref
        && (target.propset_type != smalls::invalid_type_id || target.field_index != UINT32_MAX)) {
        set_diagnostic(diagnostic, "Direct localized-string target contains propset metadata");
        return std::nullopt;
    }
    switch (target.storage) {
    case ObjectTextStorage::object_name:
        return base->name;
    case ObjectTextStorage::area_name: {
        auto* area = base->as_area();
        if (area) { return area->name; }
        break;
    }
    case ObjectTextStorage::module_name: {
        auto* module = base->as_module();
        if (module) { return module->name; }
        break;
    }
    case ObjectTextStorage::module_description: {
        auto* module = base->as_module();
        if (module) { return module->description; }
        break;
    }
    case ObjectTextStorage::propset_text_ref: {
        const auto reference = read_propset_text_ref(runtime, target, diagnostic);
        if (!reference) { return std::nullopt; }
        if (!reference->valid()) { return LocString{}; }
        const auto* authored = kernel::strings().authored_text(*reference);
        if (!authored) {
            set_diagnostic(diagnostic, "Localized-string TextRef is stale");
            return std::nullopt;
        }
        return *authored;
    }
    case ObjectTextStorage::object_tag:
    case ObjectTextStorage::object_comment:
    case ObjectTextStorage::propset_string:
    case ObjectTextStorage::propset_resref:
    case ObjectTextStorage::area_script:
    case ObjectTextStorage::module_string:
    case ObjectTextStorage::module_resref:
    case ObjectTextStorage::module_script:
    case ObjectTextStorage::none:
        break;
    }

    set_diagnostic(diagnostic, "Localized-string storage does not match its object");
    return std::nullopt;
}

bool write_text(smalls::Runtime& runtime,
    const ObjectLocStringTarget& target, const LocString& replacement,
    TextRef replacement_ref, std::string* diagnostic)
{
    if (diagnostic) { diagnostic->clear(); }
    auto* base = kernel::objects().get_object_base(target.object);
    if (!base || base->handle() != target.object) {
        set_diagnostic(diagnostic, "Localized-string target is no longer live");
        return false;
    }

    LocString* direct = nullptr;
    switch (target.storage) {
    case ObjectTextStorage::object_name:
        direct = &base->name;
        break;
    case ObjectTextStorage::area_name: {
        auto* area = base->as_area();
        direct = area ? &area->name : nullptr;
        break;
    }
    case ObjectTextStorage::module_name: {
        auto* module = base->as_module();
        direct = module ? &module->name : nullptr;
        break;
    }
    case ObjectTextStorage::module_description: {
        auto* module = base->as_module();
        direct = module ? &module->description : nullptr;
        break;
    }
    case ObjectTextStorage::propset_text_ref: {
        const auto current = read_propset_text_ref(runtime, target, diagnostic);
        const auto* definition = runtime.get_struct_def(target.propset_type);
        const auto* authored = kernel::strings().authored_text(replacement_ref);
        if (!current || !definition || !authored || *authored != replacement) {
            if (diagnostic && diagnostic->empty()) {
                *diagnostic = "Localized-string replacement TextRef is invalid";
            }
            return false;
        }
        const auto propset = runtime.find_propset_ref(
            target.propset_type, target.object);
        const auto value = smalls::detail::make_value(&runtime, replacement_ref);
        if (value.type_id != runtime.type_id("core.types.TextRef", false)
            || !runtime.get_value_data_ptr(value)) {
            set_diagnostic(diagnostic, "Localized-string TextRef allocation failed");
            return false;
        }
        if (!runtime.write_struct_value_field(propset, definition,
                target.field_index, value)) {
            set_diagnostic(diagnostic, "Localized-string TextRef replacement failed");
            return false;
        }
        return true;
    }
    case ObjectTextStorage::object_tag:
    case ObjectTextStorage::object_comment:
    case ObjectTextStorage::propset_string:
    case ObjectTextStorage::propset_resref:
    case ObjectTextStorage::area_script:
    case ObjectTextStorage::module_string:
    case ObjectTextStorage::module_resref:
    case ObjectTextStorage::module_script:
    case ObjectTextStorage::none:
        break;
    }

    if (!direct || replacement_ref.valid()) {
        set_diagnostic(diagnostic, "Localized-string direct target is invalid");
        return false;
    }
    *direct = replacement;
    return true;
}

} // namespace

PreparedObjectFields::PreparedObjectFields(PreparedObjectFields&& other) noexcept
{
    *this = std::move(other);
}

PreparedObjectFields& PreparedObjectFields::operator=(PreparedObjectFields&& other) noexcept
{
    if (this != &other) {
        intrinsic_ = std::move(other.intrinsic_);
        spatial_ = std::move(other.spatial_);
        spawns_ = std::move(other.spawns_);
        variables_ = std::move(other.variables_);
        placements_ = std::move(other.placements_);
        primitives_ = std::move(other.primitives_);
        arrays_ = std::move(other.arrays_);
        records_ = std::move(other.records_);
        references_ = std::move(other.references_);
        effects_ = std::move(other.effects_);
        direct_ = std::move(other.direct_);
        refs_ = std::move(other.refs_);
        runtime_ = std::exchange(other.runtime_, nullptr);
        strings_ = std::exchange(other.strings_, nullptr);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

PreparedObjectFields::ResolvedText PreparedObjectFields::resolve_text(smalls::Runtime& runtime, kernel::Strings& strings, const ObjectLocStringTarget& target)
{
    ERRARE("[objects/text] resolve owner={} storage={} schema={} field={}", target.object.to_ull(), int(target.storage), target.propset_type.value, target.field_index);
    auto* base = kernel::objects().get_object_base(target.object);
    require_with_context(base && base->handle() == target.object, "Localized-string owner is stale or mismatched");
    ResolvedText result;
    if (target.storage == ObjectTextStorage::propset_text_ref) {
        smalls::PropsetPoolManager::TextRefFieldStorage storage;
        require_with_context(runtime.propsets_ && runtime.propsets_->prepare_text_ref_field(runtime, target.propset_type, target.field_index, target.object, storage),
            "Localized-string TextRef storage is absent, changed or incompatible");
        result.reference = {storage.header, storage.value, target.field_index, {}};
        result.source = storage.current;
        result.authored = result.source.valid() ? strings.authored_text(result.source) : nullptr;
        require_with_context(!result.source.valid() || result.authored, "Localized-string TextRef is stale");
    } else {
        require_with_context(target.propset_type == smalls::invalid_type_id && target.field_index == UINT32_MAX,
            "Direct localized-string target contains propset metadata");
        switch (target.storage) {
        case ObjectTextStorage::object_name:
            result.direct = &base->name;
            break;
        case ObjectTextStorage::area_name:
            if (auto* area = base->as_area()) { result.direct = &area->name; }
            break;
        case ObjectTextStorage::module_name:
            if (auto* module = base->as_module()) { result.direct = &module->name; }
            break;
        case ObjectTextStorage::module_description:
            if (auto* module = base->as_module()) { result.direct = &module->description; }
            break;
        default:
            break;
        }
        require_with_context(result.direct, "Localized-string storage does not match its owner");
        result.authored = result.direct;
    }
    return result;
}

void PreparedObjectFields::prepare(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const uint32_t> elements,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    std::span<const ObjectStringAssignment> intrinsic, std::span<const ObjectSpatialAssignment> spatial,
    std::string& error, FieldEditFailure& failure, std::span<const ObjectSpawnAssignment> spawns, std::span<const ObjectVariableAssignments> variables, std::span<const InventoryPlacementAssignment> placements,
    const smalls::PropsetSnapshot& expected_arrays, const smalls::PropsetSnapshot& desired_arrays, const smalls::PropsetRecordBindings* record_bindings, std::span<const smalls::PropsetRecordAssignment> records)
{
    require_with_context(&runtime == &kernel::runtime() && &strings == &kernel::strings()
            && service_generation == kernel::services().generation(),
        "Mixed field preparation requires current kernel receivers and service generation");
    require_with_context(localized.size() <= object_locstring_batch_limit
            && strrefs.size() <= object_locstring_batch_limit - localized.size(),
        "Localized assignments exceed 128 selectors");
    require_with_context(intrinsic.size() <= object_locstring_batch_limit - localized.size() - strrefs.size(),
        "Combined text assignments exceed 128 selectors");
    require_with_context(expected.fields.size() <= smalls::propset_snapshot_fields_limit
            && desired.fields.size() <= smalls::propset_snapshot_fields_limit,
        "Primitive assignments exceed 128 ranges");
    size_t before_bytes = localized.size() * sizeof(ObjectLocalizedTextAssignment) + strrefs.size() * sizeof(ObjectStrrefAssignment)
        + intrinsic.size() * sizeof(ObjectStringAssignment);
    size_t after_bytes = before_bytes;
    std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
    size_t owner_count = 0;
    const auto admit_owner = [&](ObjectHandle owner) {
        const auto admitted = std::span{owners}.first(owner_count);
        if (std::ranges::find(admitted, owner) == admitted.end()) {
            require_with_context(owner_count < owners.size(), "Mixed fields exceed 16 owners");
            owners[owner_count++] = owner;
        }
    };
    for (const auto& row : variables) {
        admit_owner(row.owner);
    }
    require_with_context(records.size() <= smalls::record_snapshot_batch_limit && (records.empty() || record_bindings),
        "Mixed records require bindings and at most 16 arrays");
    for (const auto& row : records) {
        admit_owner(row.owner);
    }
    // Placement fields belong to the grid owner; item handles identify members.
    for (const auto& row : placements) {
        admit_owner(row.target.owner);
    }
    require_with_context(prepare_inventory_placements(placements, service_generation, placements_, error, &failure), error);
    const bool variables_ready = prepare_object_variables(variables, service_generation, variables_, error);
    require_with_context(variables_ready, error);
    for (const auto& row : expected.fields) {
        admit_owner(row.owner);
    }
    require_with_context(expected_arrays.fields.size() <= smalls::propset_snapshot_fields_limit - expected.fields.size()
            && desired_arrays.fields.size() <= smalls::propset_snapshot_fields_limit - desired.fields.size(),
        "Mixed primitive assignments exceed 128 ranges");
    for (const auto& row : expected_arrays.fields) {
        admit_owner(row.owner);
        for (const auto& element : expected.fields) {
            require_with_context(element.owner != row.owner || element.binding != row.binding,
                "Whole-array and element assignments overlap");
        }
    }
    if (!expected_arrays.fields.empty() || !desired_arrays.fields.empty() || !records.empty()) {
        size_t elements_count = 0;
        for (const auto* snapshot : {&expected, &desired, &expected_arrays, &desired_arrays}) {
            for (const auto count : {snapshot->integers.size(), snapshot->reals.size(), snapshot->booleans.size()}) {
                require_with_context(count <= smalls::propset_edit_elements_limit - elements_count,
                    "Mixed primitive assignments exceed 16384 combined values");
                elements_count += count;
            }
        }
        for (const auto& row : records) {
            for (const auto* page : {&row.expected, &row.desired}) {
                for (const auto count : {page->integers.size(), page->reals.size(), page->booleans.size(), page->strings.size(), page->objects.size()}) {
                    require_with_context(count <= smalls::propset_edit_elements_limit - elements_count,
                        "Mixed record assignments exceed 16384 combined cells");
                    elements_count += count;
                }
            }
        }
        require_with_context(records.size() <= smalls::propset_snapshot_fields_limit - expected.fields.size() - expected_arrays.fields.size()
                && records.size() <= smalls::propset_snapshot_fields_limit - desired.fields.size() - desired_arrays.fields.size(),
            "Mixed primitive and record assignments exceed 128 fields");
        if (!records.empty()) {
            const bool records_ready = runtime.prepare_propset_record_arrays(*record_bindings, records, records_, error, &failure);
            require_with_context(records_ready, error);
        }
        const bool arrays_ready = runtime.prepare_propset_arrays(bindings, expected_arrays, desired_arrays, arrays_, error, &failure);
        require_with_context(arrays_ready, error);
    } else {
        require_with_context(expected_arrays.integers.empty() && expected_arrays.reals.empty() && expected_arrays.booleans.empty()
                && desired_arrays.integers.empty() && desired_arrays.reals.empty() && desired_arrays.booleans.empty(),
            "Unused mixed array values");
    }
    require_with_context(spatial.size() <= object_spatial_slots_limit, "Spatial assignments exceed 48 slots");
    for (const auto& row : spatial) {
        admit_owner(row.target.owner);
    }
    const bool spatial_ready = prepare_object_spatial_fields(spatial, service_generation, spatial_, error, &failure);
    require_with_context(spatial_ready, error);
    require_with_context(spawns.size() <= object_spawn_owners_limit, "Spawn assignments exceed 16 owners");
    for (const auto& row : spawns) {
        admit_owner(row.owner);
    }
    const bool spawns_ready = prepare_object_spawn_points(spawns, service_generation, spawns_, error, &failure);
    require_with_context(spawns_ready, error);
    failure = FieldEditFailure::unavailable;
    effects_.intrinsic.reserve(intrinsic.size());
    for (const auto& row : intrinsic) {
        admit_owner(row.target.owner);
        charge_text(before_bytes, row.expected.capacity() + 1);
        charge_text(after_bytes, row.desired.capacity() + 1);
        if (row.expected != row.desired) { effects_.intrinsic.push_back(row); }
    }
    const bool intrinsic_ready = prepare_object_strings(intrinsic, service_generation, intrinsic_, error, &failure);
    require_with_context(intrinsic_ready, error);
    failure = FieldEditFailure::unavailable;
    for (size_t i = 0; i < localized.size(); ++i) {
        const auto& row = localized[i];
        ERRARE("[objects/text] localized row={} owner={} language={} feminine={}", i, row.target.object.to_ull(), uint32_t(row.language), row.feminine);
        admit_owner(row.target.object);
        validate_variant(row.language, row.feminine);
        validate_selected_text(row.expected);
        validate_selected_text(row.desired);
        require_with_context((row.expected_present || row.expected.empty()) && (row.desired_present || row.desired.empty()),
            "Absent localized assignments must have empty text");
        charge_text(before_bytes, row.expected.capacity());
        charge_text(before_bytes, 1);
        charge_text(after_bytes, row.desired.capacity());
        charge_text(after_bytes, 1);
        for (const auto& previous : localized.first(i)) {
            require_with_context(previous.target != row.target || previous.language != row.language || previous.feminine != row.feminine,
                "Repeated localized assignment selector");
        }
    }
    for (size_t i = 0; i < strrefs.size(); ++i) {
        const auto& row = strrefs[i];
        admit_owner(row.target.object);
        require_with_context(std::ranges::none_of(strrefs.first(i), [&](const auto& previous) { return previous.target == row.target; }),
            "Repeated StrRef assignment selector");
    }

    struct Group {
        ObjectLocStringTarget target;
        LocString value;
        LocString* direct = nullptr;
        Reference reference;
        TextRef source;
        bool changed = false;
    };
    std::vector<Group> groups;
    groups.reserve(localized.size() + strrefs.size());
    size_t current_bytes = 0;
    const auto group = [&](const ObjectLocStringTarget& target) -> Group& {
        const auto found = std::ranges::find(groups, target, &Group::target);
        if (found != groups.end()) { return *found; }
        const auto resolved = resolve_text(runtime, strings, target);
        auto& result = groups.emplace_back();
        result.target = target;
        result.direct = resolved.direct;
        result.reference = resolved.reference;
        result.source = resolved.source;
        const LocString empty;
        const auto* source = resolved.authored ? resolved.authored : &empty;
        validate_authored_text(*source, current_bytes);
        result.value = *source;
        return result;
    };
    effects_.localized.reserve(localized.size());
    effects_.strrefs.reserve(strrefs.size());
    for (size_t i = 0; i < localized.size(); ++i) {
        const auto& row = localized[i];
        ERRARE("[objects/text] compose localized row={} owner={} language={} feminine={}", i, row.target.object.to_ull(), uint32_t(row.language), row.feminine);
        auto& current = group(row.target);
        const auto id = Language::to_runtime_id(row.language, row.feminine);
        const auto value = std::ranges::find(current.value, id, &LocString::LocStringPair::first);
        const bool present = value != current.value.end();
        failure = FieldEditFailure::value_changed;
        require_with_context(present == row.expected_present && (!present || value->second == row.expected),
            "Localized-string selected expected value changed");
        failure = FieldEditFailure::unavailable;
        if (row.expected_present == row.desired_present && row.expected == row.desired) { continue; }
        if (row.desired_present) {
            require_with_context(current.value.add(row.language, row.desired, row.feminine), "Cannot compose localized-string variant");
        } else {
            current.value.remove(row.language, row.feminine);
        }
        current.changed = true;
        effects_.localized.push_back(row);
    }
    for (size_t i = 0; i < strrefs.size(); ++i) {
        const auto& row = strrefs[i];
        ERRARE("[objects/text] compose strref row={} owner={} expected={} desired={}", i, row.target.object.to_ull(), row.expected, row.desired);
        auto& current = group(row.target);
        failure = FieldEditFailure::value_changed;
        require_with_context(current.value.strref() == row.expected, "Localized-string selected StrRef changed");
        failure = FieldEditFailure::unavailable;
        if (row.expected == row.desired) { continue; }
        current.value.set_strref(row.desired);
        current.changed = true;
        effects_.strrefs.push_back(row);
    }
    size_t postimage_bytes = 0;
    std::vector<kernel::TextRefReplacement> replacements;
    replacements.reserve(groups.size());
    direct_.reserve(groups.size());
    refs_.reserve(groups.size());
    for (auto& row : groups) {
        charge_text(postimage_bytes, sizeof(LocString));
        charge_text(postimage_bytes, row.value.retained_bytes());
        if (!row.changed) { continue; }
        if (row.direct) {
            direct_.push_back({row.direct, std::move(row.value)});
        } else {
            replacements.push_back({row.source, std::move(row.value)});
            refs_.push_back(row.reference);
        }
    }
    // Every catalogue source has been copied; reserve/append may invalidate its
    // former address. Only pool/direct destinations survive preparation.
    const bool texts_ready = strings.prepare_text_refs(replacements, references_, error);
    require_with_context(texts_ready, error);
    const auto references = references_.references();
    require_with_context(references.size() == refs_.size(), "Prepared text reference count differs from destinations");
    for (size_t i = 0; i < refs_.size(); ++i) {
        refs_[i].value = references[i];
    }
    const bool primitives_ready = runtime.prepare_propset_fields(bindings, expected, desired, elements, primitives_, error, &failure);
    require_with_context(primitives_ready, error);
    runtime_ = &runtime;
    strings_ = &strings;
    generation_ = service_generation;
}

bool PreparedObjectFields::can_publish(smalls::Runtime& runtime, kernel::Strings& strings) const noexcept
{
    return runtime_ == &runtime && strings_ == &strings && generation_ == kernel::services().generation()
        && intrinsic_.ready() && intrinsic_.generation_ == generation_ && spatial_.can_publish() && spawns_.can_publish() && variables_.can_publish() && placements_.can_publish()
        && runtime.can_publish_propset_fields(primitives_) && (!arrays_.ready() || runtime.can_publish_propset_arrays(arrays_))
        && (!records_.ready() || runtime.can_publish_propset_arrays(records_))
        && strings.can_publish_text_refs(references_);
}

void PreparedObjectFields::publish_unchecked(smalls::Runtime& runtime, kernel::Strings& strings) noexcept
{
    placements_.publish_unchecked();
    variables_.publish_unchecked();
    spatial_.publish_unchecked();
    spawns_.publish_unchecked();
    (void)publish_object_strings(std::move(intrinsic_));
    strings.publish_text_refs_unchecked(std::move(references_));
    runtime.publish_propset_fields_unchecked(std::move(primitives_));
    if (arrays_.ready()) { runtime.publish_propset_arrays_unchecked(std::move(arrays_)); }
    if (records_.ready()) { runtime.publish_propset_arrays_unchecked(std::move(records_)); }
    for (auto& row : direct_) {
        *row.destination = std::move(row.value);
    }
    for (const auto& row : refs_) {
        std::memcpy(row.destination, &row.value, sizeof(row.value));
        runtime.propsets_->mark_entry_dirty(row.header, row.field);
    }
}

bool capture_object_text_assignments(smalls::Runtime& runtime, kernel::Strings& strings,
    std::span<const ObjectLocalizedTextSelection> localized, std::span<const ObjectLocStringTarget> strrefs,
    std::span<ObjectLocalizedTextAssignment> localized_output, std::span<ObjectStrrefAssignment> strref_output,
    std::string& error)
{
    ERRARE("[objects/text] capture localized={} strrefs={}", localized.size(), strrefs.size());
    try {
        require_with_context(&runtime == &kernel::runtime() && &strings == &kernel::strings(),
            "Text assignment capture requires current kernel receivers");
        require_with_context(localized.size() <= object_locstring_batch_limit
                && strrefs.size() <= object_locstring_batch_limit - localized.size()
                && localized.size() == localized_output.size() && strrefs.size() == strref_output.size(),
            "Text assignment capture requires <=128 selectors and matching outputs");
        std::array<ObjectHandle, smalls::propset_snapshot_objects_limit> owners{};
        size_t owner_count = 0;
        const auto admit_owner = [&](ObjectHandle owner) {
            const auto admitted = std::span{owners}.first(owner_count);
            if (std::ranges::find(admitted, owner) == admitted.end()) {
                require_with_context(owner_count < owners.size(), "Text assignment capture exceeds 16 owners");
                owners[owner_count++] = owner;
            }
        };
        for (size_t i = 0; i < localized.size(); ++i) {
            const auto& row = localized[i];
            ERRARE("[objects/text] capture localized row={} owner={} language={} feminine={}",
                i, row.target.object.to_ull(), uint32_t(row.language), row.feminine);
            admit_owner(row.target.object);
            validate_variant(row.language, row.feminine);
            require_with_context(std::ranges::find(localized.first(i), row) == localized.first(i).end(),
                "Repeated localized capture selector");
        }
        for (size_t i = 0; i < strrefs.size(); ++i) {
            admit_owner(strrefs[i].object);
            require_with_context(std::ranges::find(strrefs.first(i), strrefs[i]) == strrefs.first(i).end(),
                "Repeated StrRef capture selector");
        }

        struct Source {
            ObjectLocStringTarget target;
            const LocString* authored = nullptr;
        };
        std::array<Source, object_locstring_batch_limit> sources{};
        std::array<uint32_t, object_locstring_batch_limit> selected{};
        size_t source_count = 0, source_bytes = 0;
        const LocString empty;
        const auto resolve = [&](const ObjectLocStringTarget& target) {
            const auto prior = std::span{sources}.first(source_count);
            const auto found = std::ranges::find(prior, target, &Source::target);
            if (found != prior.end()) { return static_cast<uint32_t>(found - prior.begin()); }
            const auto resolved = PreparedObjectFields::resolve_text(runtime, strings, target);
            const auto* authored = resolved.authored ? resolved.authored : &empty;
            validate_authored_text(*authored, source_bytes);
            sources[source_count] = {target, authored};
            return static_cast<uint32_t>(source_count++);
        };
        for (size_t i = 0; i < localized.size(); ++i) {
            selected[i] = resolve(localized[i].target);
        }
        for (size_t i = 0; i < strrefs.size(); ++i) {
            selected[localized.size() + i] = resolve(strrefs[i]);
        }

        // All full sources are checked before selected strings are copied. These
        // borrows remain valid: no VM allocation or catalogue/native mutation.
        std::vector<ObjectLocalizedTextAssignment> values(localized.size());
        std::vector<ObjectStrrefAssignment> references(strrefs.size());
        size_t before_bytes = 0;
        charge_text(before_bytes, values.capacity() * sizeof(ObjectLocalizedTextAssignment));
        charge_text(before_bytes, references.capacity() * sizeof(ObjectStrrefAssignment));
        size_t after_bytes = before_bytes;
        for (size_t i = 0; i < localized.size(); ++i) {
            const auto& row = localized[i];
            const auto& source = *sources[selected[i]].authored;
            const auto value = std::ranges::find(source, Language::to_runtime_id(row.language, row.feminine), &LocString::LocStringPair::first);
            const bool present = value != source.end();
            auto& result = values[i];
            result.target = row.target;
            result.language = row.language;
            result.feminine = row.feminine;
            result.expected_present = result.desired_present = present;
            if (present) { result.expected = result.desired = value->second; }
            charge_text(before_bytes, result.expected.capacity());
            charge_text(before_bytes, 1);
            charge_text(after_bytes, result.desired.capacity());
            charge_text(after_bytes, 1);
        }
        for (size_t i = 0; i < strrefs.size(); ++i) {
            const auto reference = sources[selected[localized.size() + i]].authored->strref();
            references[i] = {strrefs[i], reference, reference};
        }
        static_assert(std::is_nothrow_move_assignable_v<ObjectLocalizedTextAssignment>);
        static_assert(std::is_nothrow_move_assignable_v<ObjectStrrefAssignment>);
        for (size_t i = 0; i < values.size(); ++i) {
            localized_output[i] = std::move(values[i]);
        }
        for (size_t i = 0; i < references.size(); ++i) {
            strref_output[i] = std::move(references[i]);
        }
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    PreparedObjectFields& output, std::string& error, FieldEditFailure* failure)
{
    return prepare_object_fields(runtime, strings, service_generation, bindings, expected, desired, {}, localized, strrefs, {}, output, error, failure);
}

bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const uint32_t> elements,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    std::span<const ObjectStringAssignment> intrinsic, PreparedObjectFields& output, std::string& error, FieldEditFailure* failure)
{
    return prepare_object_fields(runtime, strings, service_generation, bindings, expected, desired,
        elements, localized, strrefs, intrinsic, {}, output, error, failure);
}

bool prepare_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, uint64_t service_generation,
    const smalls::PropsetFieldBindings& bindings, const smalls::PropsetSnapshot& expected, const smalls::PropsetSnapshot& desired,
    std::span<const uint32_t> elements,
    std::span<const ObjectLocalizedTextAssignment> localized, std::span<const ObjectStrrefAssignment> strrefs,
    std::span<const ObjectStringAssignment> intrinsic, std::span<const ObjectSpatialAssignment> spatial,
    PreparedObjectFields& output, std::string& error, FieldEditFailure* failure,
    std::span<const ObjectSpawnAssignment> spawns, std::span<const ObjectVariableAssignments> variables, std::span<const InventoryPlacementAssignment> placements,
    const smalls::PropsetSnapshot& expected_arrays, const smalls::PropsetSnapshot& desired_arrays, const smalls::PropsetRecordBindings* record_bindings, std::span<const smalls::PropsetRecordAssignment> records)
{
    ERRARE("[objects/fields] prepare primitives={} localized={} strrefs={} spatial={} generation={}",
        expected.fields.size(), localized.size(), strrefs.size(), spatial.size(), service_generation);
    FieldEditFailure reason = FieldEditFailure::unavailable;
    if (failure) { *failure = reason; }
    try {
        PreparedObjectFields staged;
        staged.prepare(runtime, strings, service_generation, bindings, expected, desired, elements, localized, strrefs, intrinsic, spatial, error, reason, spawns, variables, placements, expected_arrays, desired_arrays, record_bindings, records);
        output = std::move(staged);
        if (failure) { *failure = FieldEditFailure::none; }
        error.clear();
        return true;
    } catch (const std::bad_alloc& ex) {
        if (failure) { *failure = FieldEditFailure::capacity; }
        error = error_with_context(ex.what());
        return false;
    } catch (const std::exception& ex) {
        if (failure) { *failure = reason; }
        error = error_with_context(ex.what());
        return false;
    }
}

bool publish_object_fields(smalls::Runtime& runtime, kernel::Strings& strings, PreparedObjectFields&& prepared) noexcept
{
    if (!prepared.can_publish(runtime, strings)) { return false; }
    prepared.publish_unchecked(runtime, strings);
    return true;
}

bool read_object_locstrings(smalls::Runtime& runtime,
    std::span<const ObjectLocStringTarget> targets, std::span<LocString> output,
    std::string& error)
{
    ERRARE("[objects/text] read count={} output={}", targets.size(), output.size());
    error.clear();
    try {
        require_with_context(targets.size() <= object_locstring_batch_limit && targets.size() == output.size(),
            "Invalid localized-string read batch capacity");
        if (targets.empty()) { return true; }
        require_with_context(&runtime == &kernel::runtime(), "Localized-string reads require the active Runtime");
        std::vector<LocString> staged;
        staged.reserve(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            const auto& target = targets[i];
            ERRARE("[objects/text] row={} owner={} storage={} field={}", i, target.object.to_ull(), int(target.storage), target.field_index);
            auto value = read_text(runtime, target, &error);
            if (!value) { return false; }
            staged.push_back(std::move(*value));
        }
        for (size_t i = 0; i < staged.size(); ++i) {
            output[i] = std::move(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

ObjectTextResult apply_object_locstrings(smalls::Runtime& runtime,
    std::span<ObjectLocStringEdit> edits, bool reverse, uint64_t service_generation)
{
    ERRARE("[objects/text] apply count={} reverse={} generation={}", edits.size(), reverse, service_generation);
    const auto fail = [](ObjectTextStatus status, std::string_view message) {
        return ObjectTextResult{status, 0, error_with_context(message)};
    };
    if (edits.empty()) { return {ObjectTextStatus::empty, 0, {}}; }
    try {
        if (edits.size() > object_locstring_batch_limit || &runtime != &kernel::runtime()
            || service_generation != kernel::services().generation()) {
            return fail(ObjectTextStatus::invalid_batch, "Invalid localized-string batch or service generation");
        }
        std::vector<std::array<TextRef, 2>> references;
        references.reserve(edits.size());
        for (size_t i = 0; i < edits.size(); ++i) {
            const auto& edit = edits[i];
            ERRARE("[objects/text] row={} owner={} storage={} field={}", i, edit.target.object.to_ull(), int(edit.target.storage), edit.target.field_index);
            if (edit.before == edit.after) {
                return fail(ObjectTextStatus::invalid_batch, "Localized-string edit requires a changed field");
            }
            for (size_t previous = 0; previous < i; ++previous) {
                if (edits[previous].target == edit.target) {
                    return fail(ObjectTextStatus::invalid_batch, "Localized-string edit targets must be unique");
                }
            }
            auto before_other = edit.before;
            auto after_other = edit.after;
            if (edit.kind == ObjectLocStringEditKind::localized_text) {
                if (Language::to_string(edit.language).empty()
                    || (edit.feminine && !Language::has_feminine(edit.language))) {
                    return fail(ObjectTextStatus::invalid_batch, "Localized-string language is unsupported");
                }
                before_other.remove(edit.language, edit.feminine);
                after_other.remove(edit.language, edit.feminine);
            } else if (edit.kind == ObjectLocStringEditKind::strref) {
                before_other.set_strref(UINT32_MAX);
                after_other.set_strref(UINT32_MAX);
            } else {
                return fail(ObjectTextStatus::invalid_batch, "Localized-string edit kind is invalid");
            }
            if (before_other != after_other) {
                return fail(ObjectTextStatus::invalid_batch, "Localized-string edit changed data outside its target");
            }
            std::string error;
            const auto current = read_text(runtime, edit.target, &error);
            if (!current) { return fail(ObjectTextStatus::invalid_batch, error); }
            if (*current != (reverse ? edit.after : edit.before)) {
                return fail(ObjectTextStatus::stale_value, "Localized string changed since the edit was prepared");
            }
            const bool propset = edit.target.storage == ObjectTextStorage::propset_text_ref;
            if (!propset && (edit.before_ref.valid() || edit.after_ref.valid())) {
                return fail(ObjectTextStatus::invalid_batch, "Direct localized-string edit contains TextRef storage");
            }
            if (propset && edit.before_ref.valid() != edit.after_ref.valid()) {
                return fail(ObjectTextStatus::invalid_batch, "Localized-string TextRef snapshots are incomplete");
            }
            if (propset && edit.before_ref.valid()) {
                const auto* before = kernel::strings().authored_text(edit.before_ref);
                const auto* after = kernel::strings().authored_text(edit.after_ref);
                if (!before || !after || *before != edit.before || *after != edit.after) {
                    return fail(ObjectTextStatus::invalid_batch, "Localized-string TextRef snapshots are stale");
                }
            }
            references.push_back({edit.before_ref, edit.after_ref});
        }
        // Intern only after every row passes preflight. No object is modified by
        // interning; native values and UI/history notifications are separate.
        for (size_t i = 0; i < edits.size(); ++i) {
            if (edits[i].target.storage == ObjectTextStorage::propset_text_ref && !references[i][0].valid()) {
                references[i][0] = kernel::strings().make_text_ref(edits[i].before);
                references[i][1] = kernel::strings().make_text_ref(edits[i].after);
            }
        }
        for (size_t i = 0; i < edits.size(); ++i) {
            const auto& edit = edits[i];
            ERRARE("[objects/text] publish row={} owner={} storage={} field={}", i, edit.target.object.to_ull(), int(edit.target.storage), edit.target.field_index);
            std::string error;
            try {
                if (write_text(runtime, edit.target, reverse ? edit.before : edit.after,
                        references[i][reverse ? 0 : 1], &error)) {
                    continue;
                }
            } catch (const std::exception& ex) {
                error = error_with_context(ex.what());
            }
            bool restored = true;
            // Include the attempted row: an allocation failure may interrupt a
            // direct LocString assignment after its reference changed.
            for (size_t count = i + 1; count > 0; --count) {
                const size_t previous = count - 1;
                const auto& rollback = edits[previous];
                try {
                    restored = write_text(runtime, rollback.target, reverse ? rollback.after : rollback.before,
                                   references[previous][reverse ? 1 : 0], nullptr)
                        && restored;
                } catch (const std::exception&) {
                    restored = false;
                }
            }
            if (!restored) { error += "\nLocalized-string rollback incomplete; native state is unavailable"; }
            return fail(ObjectTextStatus::failed, error.empty() ? "Localized-string batch write failed" : error);
        }
        for (size_t i = 0; i < edits.size(); ++i) {
            edits[i].before_ref = references[i][0];
            edits[i].after_ref = references[i][1];
        }
        return {ObjectTextStatus::success, static_cast<uint32_t>(edits.size()), {}};
    } catch (const std::exception& ex) {
        return fail(ObjectTextStatus::failed, ex.what());
    }
}

} // namespace nw

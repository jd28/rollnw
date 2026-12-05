#pragma once

#include "admission.hpp"

#include "../objects/ObjectText.hpp"
#include "../smalls/propset_views.hpp"

namespace nw::server {

struct TextFieldTarget {
    ObjectHandle owner{};
    uint32_t field = 0;
    auto operator<=>(const TextFieldTarget&) const = default;
};

// Grant/version discriminator only; plain value rows carry no translation.
constexpr uint32_t plain_text_selector = UINT32_MAX - 1;

// Canonical LocString translation ID; UINT32_MAX selects StrRef in grant and
// version keys only. Neither identity grants access to an owner or selector.
struct TextFieldSelection {
    ObjectHandle owner{};
    uint32_t field = 0, translation = UINT32_MAX;
    auto operator<=>(const TextFieldSelection&) const = default;
};

struct TextFieldDescription {
    std::string name;
    ObjectTextStorage storage = ObjectTextStorage::none;
    ObjectType object_type = ObjectType::invalid; // Intrinsic restriction; invalid is unrestricted.
    bool operator==(const TextFieldDescription&) const = default;
};

class TextBindings {
public:
    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t runtime_generation() const noexcept { return runtime_generation_; }
    std::span<const TextFieldDescription> fields() const noexcept { return fields_; }

private:
    friend bool declare_text_assignments(smalls::Runtime&, uint64_t, uint64_t,
        std::span<const smalls::TextAssignmentDefinition>, TextBindings&, std::string&);
    friend bool current_text_bindings(smalls::Runtime&, const TextBindings&, std::string&);
    friend bool resolve_text_targets(smalls::Runtime&, const TextBindings&,
        std::span<const TextFieldTarget>, std::span<ObjectLocStringTarget>, std::string&, AdmissionFailure*);
    friend bool resolve_string_targets(smalls::Runtime&, const TextBindings&,
        std::span<const TextFieldTarget>, std::span<ObjectStringTarget>, std::string&, AdmissionFailure*);
    struct Local {
        std::string schema_name, field_name;
        smalls::TypeID schema{}, type{};
        const smalls::StructDef* definition = nullptr; // Identity only until current Runtime is checked.
        uint32_t field = UINT32_MAX, offset = 0, size = 0, count = 0;
    };
    uint64_t world_ = 0, generation_ = 0, runtime_generation_ = 0;
    std::vector<TextFieldDescription> fields_;
    std::vector<Local> local_;
};

// Cold compilation: <=4096 declarations/1 MiB owned metadata, sorted one-based
// IDs. Reject duplicate names/native destinations. No owner/component creation,
// read-provider execution or permission inference. Failure preserves output.
bool declare_text_assignments(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::TextAssignmentDefinition> input, TextBindings& output, std::string& error);

// Current context only, without native owner/content reads. World/generation
// equality with another table or request remains explicit caller admission.
bool current_text_bindings(smalls::Runtime& runtime, const TextBindings& bindings, std::string& error);

// Metadata and full-handle shape/intrinsic restriction only. Unknown IDs return
// false; no native object lookup or read/write permission is implied.
bool valid_text_field_target(const TextBindings& bindings, const TextFieldTarget& target) noexcept;

// <=128 rows/16 owners, matching output capacity. Current exact local layouts
// and full live handles -> trusted native targets. Repeated targets are allowed.
// Checks component presence without field bytes or VM values; no creation.
// Native capture/preparation subsequently proves original allocated layout and
// source-reference validity. All outputs remain unchanged on failure.
bool resolve_text_targets(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextFieldTarget> input, std::span<ObjectLocStringTarget> output, std::string& error, AdmissionFailure* failure = nullptr);

// Same bounds/lifetime as localized resolution; accepts only declared intrinsic
// string storage. Repeated reads are allowed. Never supplies permission grants.
bool resolve_string_targets(smalls::Runtime& runtime, const TextBindings& bindings,
    std::span<const TextFieldTarget> input, std::span<ObjectStringTarget> output,
    std::string& error, AdmissionFailure* failure = nullptr);

} // namespace nw::server

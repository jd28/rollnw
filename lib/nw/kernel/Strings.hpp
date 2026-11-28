#pragma once

#include "../i18n/LocString.hpp"
#include "../i18n/TextRef.hpp"
#include "../i18n/Tlk.hpp"
#include "../log.hpp"
#include "../util/InternedString.hpp"
#include "Kernel.hpp"

#include <absl/container/node_hash_set.h>

#include <array>
#include <filesystem>
#include <limits>
#include <span>
#include <string_view>

namespace nw {
class PreparedObjectFields;
}

namespace nw::kernel {

inline constexpr size_t text_ref_batch_limit = 128;
inline constexpr size_t text_ref_batch_bytes_limit = 1024 * 1024;
inline constexpr size_t text_ref_authoring_count_limit = 100'000;
inline constexpr size_t text_ref_authoring_bytes_limit = 64 * 1024 * 1024;

struct TextRefReplacement {
    TextRef source;
    LocString authored;
};

struct Strings;

// Owns complete replacement entries, preserving source runtime overrides. The
// exclusive prepare/publish interval cannot cross an event-loop turn or permit
// Strings mutations, service replacement or an independent preparation. Atomic
// replacement into the same output is allowed. Discard never accesses borrows.
class PreparedTextRefs {
public:
    PreparedTextRefs() = default;
    PreparedTextRefs(const PreparedTextRefs&) = delete;
    PreparedTextRefs& operator=(const PreparedTextRefs&) = delete;
    PreparedTextRefs(PreparedTextRefs&& other) noexcept;
    PreparedTextRefs& operator=(PreparedTextRefs&& other) noexcept;

    bool ready() const noexcept { return ready_; }
    std::span<const TextRef> references() const noexcept { return {references_.data(), count_}; }

private:
    friend struct Strings;
    struct TextEntry {
        LocString text;
        LocString overrides;
    };

    const Strings* strings_ = nullptr;
    uint64_t generation_ = 0;
    size_t original_size_ = 0;
    size_t original_authoring_count_ = 0;
    size_t original_authoring_bytes_ = 0;
    size_t bytes_ = 0;
    size_t count_ = 0;
    bool ready_ = false;
    std::array<TextRef, text_ref_batch_limit> references_{};
    Vector<TextEntry> entries_;
};

struct Strings : public Service {
    const static std::type_index type_index;

    Strings(MemoryResource* memory);
    virtual ~Strings() = default;

    /// Initializes strings system
    virtual void initialize(ServiceInitTime time) override;

    /// Gets string by LocString
    /// @note if Tlk strref, use that; if not look in localized strings
    String get(const LocString& locstring, bool feminine = false) const;

    /// Gets string by TextRef using global language.
    String get(TextRef ref, bool feminine = false) const;

    /// Gets string by TextRef using a specific language.
    String get(TextRef ref, LanguageID language, bool feminine = false) const;

    // Authored inspection display: requested inline language, TLK, then first
    // nonempty authored entry. Ignores runtime overrides; invalid language/ref
    // or empty authored input yields empty. Existing gameplay get() is unchanged.
    String get_authored(const LocString& text, LanguageID language) const;
    String get_authored(TextRef ref, LanguageID language) const;

    /// Gets string by Tlk strref
    String get(uint32_t strref, bool feminine = false) const;

    /// Creates a text ref with an optional TLK fallback.
    TextRef make_text_ref(uint32_t strref = std::numeric_limits<uint32_t>::max());

    /// Creates a text ref from legacy localized string data.
    TextRef make_text_ref(const LocString& locstring);

    // Proposed references remain unresolved until publication. Failure preserves
    // output, logical entries and quota; catalogue capacity may grow. Source zero
    // has no overrides; a nonzero source must resolve in this service.
    bool prepare_text_refs(std::span<const TextRefReplacement> replacements,
        PreparedTextRefs& prepared, std::string& error);
    bool publish_text_refs(PreparedTextRefs&& prepared) noexcept;

    // Only successful publications through the prepared path are charged. Legacy
    // loading/setters are excluded; these are not global text-memory statistics.
    size_t authoring_text_ref_count() const noexcept { return authoring_text_ref_count_; }
    size_t authoring_text_bytes() const noexcept { return authoring_text_bytes_; }

    /// Clones a text ref so runtime mutation does not affect shared authored text.
    TextRef clone_text_ref(TextRef ref);

    /// Sets authored inline text on a text ref.
    bool set_text(TextRef ref, LanguageID language, StringView str, bool feminine = false);

    /// Sets a runtime text override on a text ref.
    bool set_text_override(TextRef ref, LanguageID language, StringView str, bool feminine = false);

    /// Clears a runtime text override on a text ref.
    void clear_text_override(TextRef ref, LanguageID language, bool feminine = false);

    // Read-only authored data, without runtime overrides. Borrow expires on any
    // Strings mutation or service replacement. Invalid references return null.
    const LocString* authored_text(TextRef ref) const;

    /// Converts text ref authored data to a legacy LocString.
    LocString to_locstring(TextRef ref, bool include_overrides = false) const;

    /// Gets interned string
    /// @note Return will not be valid if there is no interned string
    InternedString get_interned(StringView str) const;

    /// Interns a string
    /// @note Multiple calls to `intern` with the same string will and must return
    /// the same exact underlying string, such that equality can be determined
    /// by a comparison of pointers.
    InternedString intern(StringView str);

    /// Interns a string by strref
    /// @note Multiple calls to `intern` with the same string will and must return
    /// the same exact underlying string, such that equality can be determined
    /// by a comparison of pointers.
    InternedString intern(uint32_t strref);

    /// Loads a modules custom Tlk and feminine version if available
    bool load_custom_tlk(const std::filesystem::path& path);

    /// Loads a dialog Tlk and feminine version if available
    void load_dialog_tlk(const std::filesystem::path& path);

    /// Gets the global string memory pool
    nw::MemoryPool* pool() noexcept;

    /// Gets the language ID that is considered 'default'
    /// @note This determines the character encoding of strings as they are stored
    /// in game resources, TLK, GFF, etc.  In EE the only encoding that isn't CP1252
    /// is Polish, so generally safe to not worry too much.
    LanguageID global_language() const noexcept;

    /// Sets the language ID that is considered 'default'
    void set_global_language(LanguageID language) noexcept;

    nlohmann::json stats() const override;

    /// Unloads a modules custom Tlk and feminine version if available
    void unload_custom_tlk();

private:
    friend class nw::PreparedObjectFields;
    using TextEntry = PreparedTextRefs::TextEntry;

    bool can_publish_text_refs(const PreparedTextRefs& prepared) const noexcept;
    void publish_text_refs_unchecked(PreparedTextRefs&& prepared) noexcept;

    TextEntry* get_text_entry(TextRef ref);
    const TextEntry* get_text_entry(TextRef ref) const;

    Tlk dialog_;
    Tlk dialogf_;
    Tlk custom_;
    Tlk customf_;

    Vector<TextEntry> text_entries_;
    size_t authoring_text_ref_count_ = 0;
    size_t authoring_text_bytes_ = 0;

    // Node hash set for pointer stability
    absl::node_hash_set<String> interned_;
    nw::MemoryPool string_pool_;

    LanguageID global_lang_ = LanguageID::english;
};

inline Strings& strings()
{
    auto res = services().get_mut<Strings>();
    if (!res) {
        throw std::runtime_error("kernel: unable to load strings service");
    }
    return *res;
}

} // namespace nw::kernel

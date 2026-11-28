#pragma once

#include "../i18n/Language.hpp"

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <limits>

namespace nw {

struct LocString {
    using LocStringPair = std::pair<uint32_t, String>;
    using Storage = Vector<LocStringPair>;
    using size_type = Storage::size_type;
    using iterator = Storage::iterator;
    using const_iterator = Storage::const_iterator;

    explicit LocString(uint32_t strref = std::numeric_limits<uint32_t>::max());
    LocString(const LocString&) = default;
    LocString(LocString&&) = default;

    /// Add a localized string.
    bool add(LanguageID language, StringView str, bool feminine = false);

    /// Gets a localized string.
    String get(LanguageID language, bool feminine = false) const;

    /// Determines if a localized string is set
    bool contains(LanguageID language, bool feminine = false) const;

    /// Removes a localized string
    void remove(LanguageID language, bool feminine = false);

    /// Sets string reference
    void set_strref(uint32_t strref);

    /// Gets number of localized strings
    size_type size() const;

    // Conservative owned storage, excluding this object. Includes vector/string
    // capacities (also small-string capacity); saturates on size_t overflow.
    size_t retained_bytes() const noexcept;

    /// Gets string reference
    uint32_t strref() const;

    /// Iterators
    iterator begin();
    iterator end();
    const_iterator begin() const;
    const_iterator end() const;

    /// Operators
    LocString& operator=(const LocString&) = default;
    LocString& operator=(LocString&&) = default;
    bool operator==(const LocString& other) const;

private:
    uint32_t strref_ = std::numeric_limits<uint32_t>::max();
    Storage strings_;
};

void from_json(const nlohmann::json& j, LocString& loc);
void to_json(nlohmann::json& j, const LocString& loc);

} // namespace nw

#include "smalls_creature_feats.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/util/error_context.hpp>

#include <algorithm>

namespace nw::toolset {
namespace {
constexpr size_t rows_limit = 65536;
constexpr size_t bytes_limit = 16 * 1024 * 1024;
unsigned char fold_ascii(unsigned char value) noexcept
{
    if (value >= 'A' && value <= 'Z') {
        return static_cast<unsigned char>(value + ('a' - 'A'));
    }
    return value;
}

bool contains_casefold_ascii(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) {
        return true;
    }
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
               [](unsigned char lhs, unsigned char rhs) {
                   return fold_ascii(lhs) == fold_ascii(rhs);
               })
        != haystack.end();
}

int compare_casefold_ascii(std::string_view lhs, std::string_view rhs) noexcept
{
    const size_t count = std::min(lhs.size(), rhs.size());
    for (size_t index = 0; index < count; ++index) {
        const auto left = fold_ascii(static_cast<unsigned char>(lhs[index]));
        const auto right = fold_ascii(static_cast<unsigned char>(rhs[index]));
        if (left != right) {
            return left < right ? -1 : 1;
        }
    }
    if (lhs.size() == rhs.size()) {
        return 0;
    }
    return lhs.size() < rhs.size() ? -1 : 1;
}

} // namespace

std::string_view CreatureFeatViewSnapshot::text_view(CreatureFeatTextSlice slice) const noexcept
{
    if (slice.offset > text.size() || slice.length > text.size() - slice.offset) {
        return {};
    }
    return std::string_view{text}.substr(slice.offset, slice.length);
}

bool build_creature_feat_rows(std::span<const CreatureFeatDefinition> definitions,
    std::span<const uint32_t> assigned, ObjectHandle object, std::string_view query,
    bool read_only, CreatureFeatViewSnapshot& output, std::string& error)
{
    ERRARE("[client/feats] owner {} definitions {} assignments {} limit {}", object.to_ull(), definitions.size(), assigned.size(), rows_limit);
    try {
        require_with_context(object.type == ObjectType::creature && object.id != object_invalid
                && object.version != ObjectHandle::max_version,
            "Invalid Feats presentation owner");
        require_with_context(definitions.size() <= rows_limit && assigned.size() <= rows_limit,
            "Feat presentation row budget exceeded");
        require_with_context(std::ranges::is_sorted(assigned)
                && std::ranges::adjacent_find(assigned) == assigned.end()
                && (assigned.empty() || assigned.back() <= INT32_MAX),
            "Invalid assigned feat IDs");
        CreatureFeatViewSnapshot staged;
        staged.object = object;
        staged.read_only = read_only;
        staged.rows.reserve(definitions.size());
        size_t assigned_index = 0;
        int32_t previous_id = -1;
        for (const auto& definition : definitions) {
            ERRARE("[client/feats] key {} previous {} name strref {}", definition.id, previous_id, definition.name_strref);
            require_with_context(definition.id > previous_id && definition.name_strref >= 0,
                "Invalid or unordered feat definition");
            previous_id = definition.id;
            auto name = kernel::strings().get(static_cast<uint32_t>(definition.name_strref));
            if (name.empty() || name.starts_with("Bad Strref")) { name = "Feat " + std::to_string(definition.id); }
            if (!contains_casefold_ascii(name, query)) { continue; }
            const auto id = static_cast<uint32_t>(definition.id);
            while (assigned_index < assigned.size() && assigned[assigned_index] < id) {
                ++assigned_index;
            }
            const bool selected = assigned_index < assigned.size() && assigned[assigned_index] == id;
            const size_t row_bytes = staged.rows.capacity() * sizeof(CreatureFeatRow);
            ERRARE("[client/feats] row bytes {} text bytes {} label bytes {} budget {}", row_bytes, staged.text.size(), name.size(), bytes_limit);
            require_with_context(row_bytes <= bytes_limit && staged.text.size() <= bytes_limit - row_bytes
                    && name.size() <= bytes_limit - row_bytes - staged.text.size(),
                "Feat presentation text budget exceeded");
            const auto offset = static_cast<uint32_t>(staged.text.size());
            staged.text += name;
            staged.rows.push_back({id, {offset, static_cast<uint32_t>(name.size())}, selected});
        }
        std::sort(staged.rows.begin(), staged.rows.end(), [&staged](const auto& lhs, const auto& rhs) {
            const auto left = staged.text_view(lhs.name), right = staged.text_view(rhs.name);
            if (left.empty() != right.empty()) { return !left.empty(); }
            const int order = compare_casefold_ascii(left, right);
            return order == 0 ? lhs.feat_id < rhs.feat_id : order < 0;
        });
        ERRARE("[client/feats] retained rows {} text {} budget {}", staged.rows.capacity() * sizeof(CreatureFeatRow), staged.text.capacity(), bytes_limit);
        require_with_context(staged.text.capacity() <= bytes_limit - staged.rows.capacity() * sizeof(CreatureFeatRow),
            "Feat presentation retained storage budget exceeded");
        staged.assigned_count = static_cast<uint32_t>(assigned.size());
        staged.status = CreatureFeatViewStatus::ready;
        error.clear();
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::toolset

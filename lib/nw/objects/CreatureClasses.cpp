#include "CreatureClasses.hpp"

#include "../util/error_context.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace nw {

bool validate_creature_classes(std::span<const CreatureClassState> input, std::string& error)
{
    ERRARE("[classes] validate owners={} limit={}", input.size(), creature_classes_batch_limit);
    error.clear();
    try {
        require_with_context(input.size() <= creature_classes_batch_limit, "Class state batch exceeds limit");
        size_t bytes = input.size_bytes();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& state = input[i];
            ERRARE("[classes] batch={} owner={} rows={}", i, state.owner.to_ull(), state.rows.size());
            require_with_context(state.owner.type == ObjectType::creature && state.owner.id != object_invalid
                    && state.owner.version != ObjectHandle::max_version,
                "Invalid class state owner");
            require_with_context(std::ranges::none_of(input.first(i), [&](const auto& prior) { return prior.owner == state.owner; }),
                "Repeated class state owner");
            require_with_context(state.rows.size() <= creature_classes_rows_limit
                    && state.rows.capacity() <= (creature_class_bytes_limit - bytes) / sizeof(CreatureClassLevel),
                "Class state storage exceeds limit");
            bytes += state.rows.capacity() * sizeof(CreatureClassLevel);
            int32_t previous = -1;
            for (const auto& row : state.rows) {
                ERRARE("[classes] slot={} id={} level={} previous_slot={}", row.slot, row.class_id, row.level, previous);
                require_with_context(row.slot > previous && row.class_id >= 0 && row.level > 0, "Invalid or unordered class state row");
                previous = row.slot;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool validate_creature_class_rules(std::span<const CreatureClassRule> input, std::string& error)
{
    ERRARE("[classes] validate rules={} limit={}", input.size(), creature_class_rules_limit);
    error.clear();
    try {
        require_with_context(input.size() <= creature_class_rules_limit, "Class rule batch exceeds limit");
        size_t bytes = input.size_bytes();
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[classes] rule={} minimum={} maximum={} label_bytes={}", i, row.minimum_level, row.maximum_level, row.label.size());
            require_with_context(row.minimum_level > 0 && row.maximum_level >= row.minimum_level, "Invalid class level bounds");
            require_with_context(!row.label.empty() && row.label.size() <= creature_class_text_limit && row.label.find('\0') == row.label.npos,
                "Invalid class label");
            require_with_context(row.label.capacity() < creature_class_bytes_limit - bytes, "Class rule storage exceeds limit");
            bytes += row.label.capacity() + 1;
            try {
                (void)nlohmann::json(row.label).dump();
            } catch (const std::exception& ex) {
                throw std::runtime_error(error_with_context(ex.what()));
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw

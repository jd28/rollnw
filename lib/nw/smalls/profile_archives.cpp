#include "runtime.hpp"

#include "../kernel/Config.hpp"
#include "../util/error_context.hpp"

#include <nlohmann/json.hpp>

namespace nw::smalls {
bool Runtime::register_profile_archive_migration(StringView profile, ProfileArchiveMigration migration, std::string& error)
{
    ERRARE("[profile/archives] register profile='{}'", profile);
    error.clear();
    try {
        const auto& selected = kernel::config().profile();
        require_with_context(selected && *selected == profile && migration && !profile_archive_migration_,
            "Archive migration requires the selected profile and an unregistered Runtime");
        profile_archive_migration_root_ = profile;
        profile_archive_migration_ = migration;
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Runtime::migrate_profile_archives(std::span<const nlohmann::json> input,
    std::span<nlohmann::json> output, std::string& error)
{
    ERRARE("[profile/archives] normalize objects={}", input.size());
    error.clear();
    try {
        require_with_context(input.size() <= 16 && input.size() == output.size(), "Invalid archive normalization batch");
        for (const auto& source : input) {
            require_with_context(source.is_object(), "Archive normalization requires object envelopes");
        }
        std::vector<nlohmann::json> staged(input.size());
        if (profile_archive_migration_) {
            const auto& selected = kernel::config().profile();
            require_with_context(selected && *selected == profile_archive_migration_root_, "Archive migration profile changed");
            const bool migrated = profile_archive_migration_(input, staged, error);
            require_with_context(migrated, error.empty() ? "Profile archive migration failed" : error);
            for (const auto& replacement : staged) {
                require_with_context(replacement.is_null() || replacement.is_object(), "Archive migration returned a non-object replacement");
            }
        }
        for (size_t i = 0; i < output.size(); ++i) {
            output[i].swap(staged[i]);
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::smalls

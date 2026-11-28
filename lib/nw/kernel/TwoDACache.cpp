#include "TwoDACache.hpp"

#include "../resources/ResourceManager.hpp"
#include "../util/error_context.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace nw::kernel {

const std::type_index TwoDACache::type_index{typeid(TwoDACache)};

TwoDACache::TwoDACache(MemoryResource* memory)
    : Service(memory)
{
}

void TwoDACache::clear()
{
    if (!sources_.empty() && source_state_ == SourceState::available) {
        source_state_ = SourceState::cleared;
    }
    sources_.clear();
    cached_2das_.clear();
}

const StaticTwoDA* TwoDACache::get(StringView tda)
{
    Resource res{tda, ResourceType::twoda};
    return get(res);
}

const StaticTwoDA* TwoDACache::get(const Resource& tda)
{
    if (tda.type != ResourceType::twoda) {
        return nullptr;
    }
    auto it = cached_2das_.find(tda);
    if (it != std::end(cached_2das_)) {
        return it->second.get();
    }
    try {
        const auto generation = kernel::resman().generation();
        auto t = std::make_unique<StaticTwoDA>(kernel::resman().demand(tda));
        if (source_state_ == SourceState::available) {
            auto recorded = sources_.find(tda);
            if (recorded == sources_.end() && sources_.size() == twoda_sources_limit) {
                source_state_ = SourceState::limit_exceeded;
                failed_source_ = tda;
            } else {
                const auto source = content_receipt(t->source_bytes());
                const bool changed = generation != kernel::resman().generation();
                if (recorded == sources_.end()) {
                    sources_.emplace(tda, SourceRecord{source, generation, t->is_valid(), changed});
                } else if (changed || recorded->second.source != source
                    || recorded->second.valid != t->is_valid()
                    || recorded->second.resource_generation != generation) {
                    recorded->second.conflicted = true;
                }
            }
        }
        if (t->is_valid()) {
            const auto* result = t.get();
            cached_2das_.emplace(tda, std::move(t));
            return result;
        }
    } catch (...) {
        if (source_state_ == SourceState::available) {
            source_state_ = SourceState::load_failed;
            failed_source_ = tda;
        }
        throw;
    }

    return nullptr;
}

bool TwoDACache::describe_sources(std::span<const Resource> input,
    std::vector<TwoDASourceDescription>& output, std::string& error) const
{
    ERRARE("[kernel/twoda-sources] selections {} limit {} recorded {}", input.size(), twoda_sources_limit, sources_.size());
    try {
        ERRARE("[kernel/twoda-sources] first incomplete resource '{}' name bytes {}",
            failed_source_.resref.view().substr(0, 256), failed_source_.resref.length());
        require_with_context(source_state_ != SourceState::cleared, "Table sources require a fresh cache after clear");
        require_with_context(source_state_ != SourceState::limit_exceeded, "Table sources exceeded 4096 recorded inputs; require a fresh cache");
        require_with_context(source_state_ != SourceState::load_failed, "Table sources are incomplete after a throwing load; require a fresh cache");
        require_with_context(input.size() <= twoda_sources_limit, "Table source batch exceeds 4096 selections");
        std::vector<TwoDASourceDescription> staged;
        size_t bytes = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& resource = input[i];
            const auto name = resource.resref.view();
            ERRARE("[kernel/twoda-sources] selection {} resource '{}' name bytes {} type {}",
                i, name.substr(0, 256), name.size(), int32_t(resource.type));
            require_with_context(resource.type == ResourceType::twoda, "Table source requires a 2DA resource");
            require_with_context(!name.empty() && name.size() <= 256 && name.find('\0') == name.npos,
                "Table source name requires 1..256 bytes without NUL");
            const auto recorded = sources_.find(resource);
            require_with_context(recorded != sources_.end(), "Table source has not been requested");
            const auto& row = recorded->second;
            require_with_context(!row.conflicted, "Table source changed between demands; derived consumers may use different inputs");
            ERRARE("[kernel/twoda-sources] loaded resource generation {} current {}", row.resource_generation, kernel::resman().generation());
            require_with_context(row.resource_generation == kernel::resman().generation(), "Table source has a stale resource generation");
            const size_t count = sizeof(TwoDASourceDescription) + name.size();
            ERRARE("[kernel/twoda-sources] payload bytes {} adding {} limit {}", bytes, count, twoda_sources_bytes_limit);
            require_with_context(count <= twoda_sources_bytes_limit - bytes, "Table source metadata exceeds 1 MiB");
            bytes += count;
            staged.push_back({std::string{name}, row.source, row.valid});
        }
        std::ranges::sort(staged, {}, &TwoDASourceDescription::resource);
        const auto duplicate = std::ranges::adjacent_find(staged, [](const auto& a, const auto& b) { return a.resource == b.resource; });
        if (duplicate != staged.end()) {
            ERRARE("[kernel/twoda-sources] duplicate resource '{}'", StringView{duplicate->resource});
            require_with_context(false, "Duplicate table source selection");
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

nlohmann::json TwoDACache::stats() const
{
    nlohmann::json j;
    j["twoda cache service"] = {
        {"total_cached_twodas", cached_2das_.size()}};
    return j;
}

} // namespace nw::kernel

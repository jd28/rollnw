#include "rule_catalogue_cache.hpp"

#include "../util/error_context.hpp"

#include <algorithm>
#include <bit>
#include <type_traits>

namespace nw::server {
namespace {

uint32_t page_count(uint32_t total)
{
    return std::max(1u, (total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
}
uint32_t row_count(uint32_t total, uint32_t page)
{
    return std::min(smalls::record_snapshot_page_limit, total - page * smalls::record_snapshot_page_limit);
}

struct Budget {
    size_t used = 0, limit = rule_catalogue_cache_bytes_limit;
    void add(size_t bytes)
    {
        ERRARE("[server/rule-cache] retained {} adding {} limit {}", used, bytes, limit);
        require_with_context(bytes <= limit - used, "Rule catalogue cache storage limit exceeded");
        used += bytes;
    }
    template <typename T>
    void vector(const std::vector<T>& values) { add(values.capacity() * sizeof(T)); }
    void text(const std::string& value) { add(value.capacity() + 1); }
    void columns(const std::vector<smalls::RecordColumn>& values)
    {
        vector(values);
        for (const auto& column : values) {
            text(column.name);
            text(column.declared_type);
            text(column.element_type);
        }
    }
    template <typename Page>
    void cells(const Page& page)
    {
        vector(page.integers);
        vector(page.reals);
        vector(page.booleans);
        vector(page.strings);
        for (const auto& value : page.strings) {
            text(value);
        }
    }
};

void check_key(const ViewTransferKey& expected, ViewKind kind, ViewContext actual)
{
    ERRARE("[server/rule-cache] expected kind {} world {} subscription {} sequence {}; actual world {} subscription {} sequence {}",
        uint32_t(expected.kind), expected.context.world, expected.context.subscription, expected.context.sequence,
        actual.world, actual.subscription, actual.sequence);
    std::string error;
    const bool valid = valid_view_transfer_message({ViewTransferOp::begin, expected, 32}, error);
    require_with_context(valid, error);
    require_with_context(expected.kind == kind && expected.context == actual, "Unrequested rule catalogue transfer");
}
void newer(ViewContext next, ViewContext prior)
{
    ERRARE("[server/rule-cache] next world {} subscription {} sequence {}; prior world {} subscription {} sequence {}",
        next.world, next.subscription, next.sequence, prior.world, prior.subscription, prior.sequence);
    if (!prior.world) { return; }
    require_with_context(next.world == prior.world && next.subscription > prior.subscription && next.sequence >= prior.sequence,
        "Stale rule catalogue subscription/sequence or changed world");
}
bool same_page(const RuleCataloguePageValues& left, const RuleCataloguePageValues& right)
{
    return left.catalogue == right.catalogue && left.page == right.page && left.integers == right.integers
        && left.booleans == right.booleans && left.strings == right.strings && left.reals.size() == right.reals.size()
        && std::equal(left.reals.begin(), left.reals.end(), right.reals.begin(), [](float a, float b) {
               return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
           });
}

} // namespace

bool RuleCatalogueCache::complete(uint32_t catalogue) const noexcept
{
    return catalogue && catalogue <= manifest_.catalogues.size()
        && acquired_[catalogue - 1] == page_count(manifest_.catalogues[catalogue - 1].total);
}

bool RuleCatalogueCache::contains(uint32_t catalogue, uint32_t page) const noexcept
{
    return catalogue && catalogue <= manifest_.catalogues.size()
        && page < page_count(manifest_.catalogues[catalogue - 1].total)
        && present_[first_pages_[catalogue - 1] + page];
}

bool install_rule_catalogue_manifests(std::span<const ViewTransferKey> expected,
    std::span<const ViewSnapshot> received, std::span<RuleCatalogueCache> output, std::string& error)
{
    ERRARE("[server/rule-cache] manifests expected {} received {} output {}", expected.size(), received.size(), output.size());
    error.clear();
    try {
        require_with_context(expected.size() == received.size() && expected.size() == output.size() && expected.size() <= view_batch_limit,
            "Invalid rule catalogue manifest install batch");
        std::array<RuleCatalogueCache, view_batch_limit> staged;
        std::array<bool, view_batch_limit> replace{}, refresh{};
        Budget aggregate;
        for (size_t i = 0; i < received.size(); ++i) {
            ERRARE("[server/rule-cache] manifest peer {}", i);
            const auto* view = std::get_if<RuleCatalogueManifestView>(&received[i]);
            require_with_context(view, "Expected rule catalogue manifest view");
            check_key(expected[i], ViewKind::rule_catalogue_manifest, view->context);
            const bool valid = validate_rule_catalogue_manifests({view, 1}, error);
            require_with_context(valid, error);
            const auto& prior = output[i];
            if (prior.manifest_.generation) {
                require_with_context(view->context.world == prior.manifest_.context.world, "Rule catalogue cache world changed; reset required");
                require_with_context(view->generation >= prior.manifest_.generation, "Stale rule catalogue generation");
                if (view->generation == prior.manifest_.generation) {
                    require_with_context(view->catalogues == prior.manifest_.catalogues, "Rule catalogue metadata changed within a generation");
                    if (view->context == prior.manifest_.context) { continue; }
                    refresh[i] = true;
                }
                newer(view->context, prior.manifest_.context);
                newer(view->context, prior.last_key_.context);
                if (refresh[i]) { continue; }
            }
            auto& next = staged[i];
            next.manifest_ = *view;
            const auto count = view->catalogues.size();
            next.first_pages_.reserve(count);
            next.acquired_.resize(count);
            uint32_t pages = 0;
            for (const auto& descriptor : view->catalogues) {
                next.first_pages_.push_back(pages);
                pages += page_count(descriptor.total);
            }
            next.pages_.resize(pages);
            next.present_.resize(pages);
            Budget budget{sizeof(RuleCatalogueCache)};
            budget.vector(next.manifest_.catalogues);
            for (const auto& descriptor : next.manifest_.catalogues) {
                budget.text(descriptor.name);
                budget.text(descriptor.schema);
                budget.columns(descriptor.columns);
            }
            budget.vector(next.first_pages_);
            budget.vector(next.acquired_);
            budget.vector(next.pages_);
            budget.vector(next.present_);
            next.retained_bytes_ = budget.used;
            aggregate.add(budget.used);
            replace[i] = true;
        }
        for (size_t i = 0; i < output.size(); ++i) {
            if (replace[i]) {
                output[i] = std::move(staged[i]);
            } else if (refresh[i]) {
                output[i].manifest_.context = expected[i].context;
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool install_rule_catalogue_pages(const ViewTransferKey& expected, std::span<const RuleCatalogueRequest> requests,
    const ViewSnapshot& received, RuleCatalogueCache& output, std::string& error)
{
    ERRARE("[server/rule-cache] install pages requested {} retained {}", requests.size(), output.retained_bytes_);
    error.clear();
    try {
        const auto* view = std::get_if<RuleCataloguePagesView>(&received);
        require_with_context(view, "Expected rule catalogue page view");
        check_key(expected, ViewKind::rule_catalogue_pages, view->context);
        const bool valid = validate_rule_catalogue_pages(output.manifest_, requests, *view, error);
        require_with_context(valid, error);
        if (expected == output.last_key_) {
            require_with_context(requests.size() == output.last_count_
                    && std::equal(requests.begin(), requests.end(), output.last_requests_.begin()),
                "Changed request order for repeated rule page transfer");
        } else {
            newer(expected.context, output.manifest_.context);
            newer(expected.context, output.last_key_.context);
        }
        std::array<RuleCataloguePageValues, rule_catalogues_limit> staged;
        std::array<bool, rule_catalogues_limit> replace{}, affected{};
        Budget added{0, rule_catalogue_view_bytes_limit}, total{output.retained_bytes_};
        for (size_t i = 0; i < view->pages.size(); ++i) {
            const auto& page = view->pages[i];
            ERRARE("[server/rule-cache] install catalogue {} page {}", page.catalogue, page.page);
            const auto slot = output.first_pages_[page.catalogue - 1] + page.page;
            if (output.present_[slot]) {
                require_with_context(same_page(page, output.pages_[slot]), "Rule catalogue page changed within a generation");
                continue;
            }
            staged[i] = page;
            const auto previous = added.used;
            added.cells(staged[i]);
            total.add(added.used - previous);
            replace[i] = true;
            affected[page.catalogue - 1] = true;
        }
        // Validate each affected catalogue's complete acquired key set, one
        // bounded scratch array at a time. No pointer/index structure survives.
        for (size_t c = 0; c < output.manifest_.catalogues.size(); ++c) {
            if (!affected[c]) { continue; }
            const auto& descriptor = output.manifest_.catalogues[c];
            ERRARE("[server/rule-cache] unique keys catalogue {} '{}' total {}", c + 1, std::string_view{descriptor.name}, descriptor.total);
            std::vector<int32_t> keys;
            keys.reserve(descriptor.total);
            for (uint32_t p = 0; p < page_count(descriptor.total); ++p) {
                const auto slot = output.first_pages_[c] + p;
                if (!output.present_[slot]) { continue; }
                const auto& integers = output.pages_[slot].integers;
                keys.insert(keys.end(), integers.begin(), integers.begin() + row_count(descriptor.total, p));
            }
            for (size_t i = 0; i < view->pages.size(); ++i) {
                const auto& page = staged[i];
                if (replace[i] && page.catalogue == c + 1) {
                    keys.insert(keys.end(), page.integers.begin(), page.integers.begin() + row_count(descriptor.total, page.page));
                }
            }
            std::ranges::sort(keys);
            const auto duplicate = std::ranges::adjacent_find(keys);
            ERRARE("[server/rule-cache] acquired keys {} duplicate {}", keys.size(), duplicate == keys.end() ? 0 : *duplicate);
            require_with_context(duplicate == keys.end(), "Repeated rule key across acquired catalogue pages");
        }
        static_assert(std::is_nothrow_move_assignable_v<RuleCataloguePageValues>);
        for (size_t i = 0; i < view->pages.size(); ++i) {
            if (!replace[i]) { continue; }
            const auto& page = view->pages[i];
            const auto slot = output.first_pages_[page.catalogue - 1] + page.page;
            output.pages_[slot] = std::move(staged[i]);
            output.present_[slot] = 1;
            ++output.acquired_[page.catalogue - 1];
        }
        output.retained_bytes_ = total.used;
        output.last_key_ = expected;
        output.last_count_ = uint32_t(requests.size());
        std::copy(requests.begin(), requests.end(), output.last_requests_.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_cached_rule_catalogue_pages(const RuleCatalogueCache& input, std::span<const RuleCatalogueRequest> requests,
    std::span<smalls::RecordPage> output, std::string& error)
{
    ERRARE("[server/rule-cache] read pages requested {} output {}", requests.size(), output.size());
    error.clear();
    try {
        require_with_context(input.manifest_.generation && requests.size() <= rule_catalogues_limit && requests.size() == output.size(),
            "Missing rule catalogue manifest or invalid read batch capacity");
        std::array<smalls::RecordPage, rule_catalogues_limit> staged;
        Budget budget{requests.size() * sizeof(smalls::RecordPage), smalls::record_snapshot_bytes_limit};
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            ERRARE("[server/rule-cache] read world {} generation {} catalogue {} page {}", request.world, request.generation, request.catalogue, request.page);
            require_with_context(request.world == input.manifest_.context.world && request.generation == input.manifest_.generation
                    && request.catalogue && request.catalogue <= input.manifest_.catalogues.size(),
                "Missing/stale rule catalogue identity");
            require_with_context(std::find(requests.begin(), requests.begin() + i, request) == requests.begin() + i, "Repeated cached rule page request");
            const auto c = request.catalogue - 1;
            const auto& descriptor = input.manifest_.catalogues[c];
            require_with_context(request.page < page_count(descriptor.total), "Cached rule page index is outside the declared range");
            const auto slot = input.first_pages_[c] + request.page;
            require_with_context(input.present_[slot], "Rule catalogue page has not been acquired");
            const auto& page = input.pages_[slot];
            auto& next = staged[i];
            next = {descriptor.schema, descriptor.total, request.page * smalls::record_snapshot_page_limit,
                row_count(descriptor.total, request.page), descriptor.columns, page.integers, page.reals, page.booleans, page.strings};
            std::array<uint32_t, 4> offsets{};
            for (auto& column : next.columns) {
                const size_t type = std::min(size_t(column.type), size_t(smalls::DataValueType::string));
                column.offset = offsets[type];
                offsets[type] += next.count * column.extent;
            }
            budget.text(next.schema);
            budget.columns(next.columns);
            budget.cells(next);
        }
        std::move(staged.begin(), staged.begin() + output.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void reset_rule_catalogue_caches(std::span<RuleCatalogueCache> states)
{
    for (auto& state : states) {
        state = {};
    }
}

} // namespace nw::server

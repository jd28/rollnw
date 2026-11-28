#include "rule_catalogues.hpp"
#include "view_protocol.hpp"

#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <tuple>

namespace nw::server {
namespace {

struct Budget {
    size_t used = 0, limit = rule_catalogues_bytes_limit;
    void add(size_t bytes)
    {
        ERRARE("[server/rules] retained {} adding {} limit {}", used, bytes, limit);
        require_with_context(bytes <= limit - used, "Rule catalogue storage limit exceeded");
        used += bytes;
    }
    template <typename T>
    void grow(std::vector<T>& values, size_t count)
    {
        const auto size = values.size() + count;
        const auto capacity = values.capacity();
        if (size > capacity) {
            add((size - capacity) * sizeof(T));
            values.reserve(size);
            add((values.capacity() - size) * sizeof(T));
        }
        values.resize(size);
    }
    template <typename T>
    void vector(const std::vector<T>& values) { add(values.capacity() * sizeof(T)); }
    void string(const std::string& value) { add(value.capacity() + 1); }
    void columns(const std::vector<smalls::RecordColumn>& values)
    {
        vector(values);
        for (const auto& column : values) {
            string(column.name);
            string(column.declared_type);
            string(column.element_type);
        }
    }
    void page(const smalls::RecordPage& value)
    {
        string(value.schema);
        columns(value.columns);
        vector(value.integers);
        vector(value.reals);
        vector(value.booleans);
        vector(value.strings);
        for (const auto& text : value.strings) {
            string(text);
        }
    }
};

void validate_export(const RuleCatalogueExport& value)
{
    ERRARE("[server/rules] export '{}' language {} clients {} fields {}", value.name,
        uint32_t(value.language), uint32_t(value.clients), value.fields.size());
    require_with_context(!value.name.empty() && value.name.size() <= 256
            && value.name.find('\0') == value.name.npos,
        "Rule catalogue name requires 1..256 bytes without NUL");
    require_with_context(string::valid_utf8(value.name), "Rule catalogue name is not valid UTF-8");
    require_with_context(value.clients == smalls::PropsetClient::game
            || value.clients == smalls::PropsetClient::toolset || value.clients == smalls::PropsetClient::shared,
        "Rule catalogue requires game, toolset or shared audience");
    require_with_context(value.language == LanguageID::invalid || !Language::to_string(value.language).empty(),
        "Rule catalogue language is unknown");
}

uint32_t page_count(uint32_t total)
{
    return std::max(1u, (total + smalls::record_snapshot_page_limit - 1) / smalls::record_snapshot_page_limit);
}

} // namespace

bool freeze_rule_catalogues(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::Value> sources, std::span<const RuleCatalogueExport> exports,
    RuleCatalogues& output, std::string& error)
{
    ERRARE("[server/rules] freeze world {} generation {} sources {} exports {} previous world {} generation {}",
        world, generation, sources.size(), exports.size(), output.world_, output.generation_);
    error.clear();
    try {
        require_with_context(world && generation && (!output.world_ || (world == output.world_ && generation > output.generation_)),
            "Rule catalogue replacement requires the same world and a newer nonzero generation");
        require_with_context(sources.size() <= smalls::record_snapshot_batch_limit && exports.size() <= rule_catalogues_limit,
            "Rule catalogue source/export batch exceeds 16");
        std::vector<uint32_t> order(exports.size());
        std::iota(order.begin(), order.end(), 0u);
        for (const auto& entry : exports) {
            validate_export(entry);
        }
        const auto key = [&](uint32_t index) { return std::pair{exports[index].name, exports[index].language}; };
        std::ranges::sort(order, {}, key);
        for (size_t i = 1; i < order.size(); ++i) {
            ERRARE("[server/rules] sorted export '{}' language {}", exports[order[i]].name, uint32_t(exports[order[i]].language));
            require_with_context(key(order[i - 1]) != key(order[i]), "Repeated rule catalogue name/language");
        }

        RuleCatalogues staged;
        staged.world_ = world;
        staged.generation_ = generation;
        Budget budget;
        budget.grow(staged.catalogues_, exports.size());
        budget.grow(staged.first_pages_, exports.size());
        smalls::Runtime::ScopedRoots roots{runtime, sources.size()};
        for (const auto& source : sources) {
            roots.add(source);
        }
        for (size_t i = 0; i < order.size(); ++i) {
            const auto& entry = exports[order[i]];
            ERRARE("[server/rules] catalogue {} '{}' source {} language {}", i + 1, entry.name, entry.source, uint32_t(entry.language));
            smalls::RecordPageSelection selected{entry.source, entry.fields};
            smalls::RecordPage first;
            const bool captured = smalls::capture_record_pages(runtime, sources, {&selected, 1}, {&first, 1}, error);
            require_with_context(captured, error);
            require_with_context(std::ranges::none_of(first.columns, [](const auto& column) {
                return column.type == smalls::DataValueType::object;
            }),
                "Static rule catalogues cannot contain runtime object references");
            const auto& key_column = first.columns.front();
            require_with_context(key_column.type == smalls::DataValueType::integer && !key_column.fixed_array,
                "Rule catalogue first field must be a scalar integer record key");

            auto& descriptor = staged.catalogues_[i];
            descriptor = {std::string{entry.name}, first.schema, entry.clients, entry.language, first.total, first.columns};
            for (auto& column : descriptor.columns) {
                column.offset = 0;
            }
            budget.string(descriptor.name);
            budget.string(descriptor.schema);
            budget.columns(descriptor.columns);
            staged.first_pages_[i] = uint32_t(staged.pages_.size());
            const auto count = page_count(first.total);
            budget.grow(staged.pages_, count);
            std::vector<int32_t> keys;
            keys.reserve(first.total);
            for (uint32_t p = 0; p < count; ++p) {
                ERRARE("[server/rules] page {} of {} first {} total {}", p, count, p * smalls::record_snapshot_page_limit, descriptor.total);
                auto& page = staged.pages_[staged.first_pages_[i] + p];
                if (p == 0) {
                    page = std::move(first);
                } else {
                    selected.first = p * smalls::record_snapshot_page_limit;
                    const bool captured_page = smalls::capture_record_pages(runtime, sources, {&selected, 1}, {&page, 1}, error);
                    require_with_context(captured_page, error);
                }
                budget.page(page);
                const auto start = page.integers.begin() + page.columns.front().offset;
                keys.insert(keys.end(), start, start + page.count);
            }
            std::ranges::sort(keys);
            const auto duplicate = std::ranges::adjacent_find(keys);
            ERRARE("[server/rules] unique record keys {} duplicate {}", keys.size(), duplicate == keys.end() ? 0 : *duplicate);
            require_with_context(duplicate == keys.end(), "Repeated rule catalogue record key");
        }
        staged.retained_bytes_ = budget.used;
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool read_rule_catalogue_pages(const RuleCatalogues& input, smalls::PropsetClient client,
    std::span<const uint32_t> admitted, std::span<const RuleCatalogueRequest> requests,
    std::span<smalls::RecordPage> output, std::string& error)
{
    ERRARE("[server/rules] read world {} generation {} client {} grants {} requests {} output {}",
        input.world_, input.generation_, uint32_t(client), admitted.size(), requests.size(), output.size());
    error.clear();
    try {
        require_with_context(input.world_ && input.generation_, "Rule catalogues are not installed");
        require_with_context((client == smalls::PropsetClient::game || client == smalls::PropsetClient::toolset)
                && admitted.size() <= rule_catalogues_limit && requests.size() <= smalls::record_snapshot_batch_limit
                && requests.size() == output.size(),
            "Invalid rule catalogue audience or batch capacity");
        for (size_t i = 0; i < admitted.size(); ++i) {
            const auto id = admitted[i];
            ERRARE("[server/rules] admitted catalogue {} available {}", id, input.catalogues_.size());
            require_with_context(id && id <= input.catalogues_.size()
                    && std::find(admitted.begin(), admitted.begin() + i, id) == admitted.begin() + i,
                "Unknown or repeated admitted rule catalogue ID");
        }
        Budget budget{0, smalls::record_snapshot_bytes_limit};
        std::vector<smalls::RecordPage> staged;
        budget.grow(staged, requests.size());
        // Admission/range/budget checks precede copying any requested values.
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            ERRARE("[server/rules] request {} world {} generation {} catalogue {} page {}", i,
                request.world, request.generation, request.catalogue, request.page);
            require_with_context(request.world == input.world_ && request.generation == input.generation_,
                "Stale rule catalogue world or generation");
            require_with_context(request.catalogue && request.catalogue <= input.catalogues_.size()
                    && std::ranges::find(admitted, request.catalogue) != admitted.end(),
                "Unknown or unadmitted rule catalogue ID");
            const auto& descriptor = input.catalogues_[request.catalogue - 1];
            ERRARE("[server/rules] catalogue '{}' language {} audience {} total {} pages {}", std::string_view{descriptor.name},
                uint32_t(descriptor.language), uint32_t(descriptor.clients), descriptor.total, page_count(descriptor.total));
            require_with_context((uint8_t(client) & uint8_t(descriptor.clients)) != 0,
                "Rule catalogue is not declared for this client audience");
            require_with_context(request.page < page_count(descriptor.total), "Rule catalogue page is outside the published range");
            require_with_context(std::find(requests.begin(), requests.begin() + i, request) == requests.begin() + i,
                "Repeated rule catalogue page request");
            budget.page(input.pages_[input.first_pages_[request.catalogue - 1] + request.page]);
        }
        budget = {staged.capacity() * sizeof(smalls::RecordPage), smalls::record_snapshot_bytes_limit};
        for (size_t i = 0; i < requests.size(); ++i) {
            const auto& request = requests[i];
            ERRARE("[server/rules] copy catalogue {} page {}", request.catalogue, request.page);
            staged[i] = input.pages_[input.first_pages_[request.catalogue - 1] + request.page];
            budget.page(staged[i]);
        }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool freeze_profile_rule_catalogues(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    RuleCatalogues& output, std::string& error)
{
    ERRARE("[server/rules] freeze selected profile world {} generation {} previous world {} generation {}",
        world, generation, output.world(), output.generation());
    error.clear();
    try {
        require_with_context(world && generation && (!output.world() || (world == output.world() && generation > output.generation())),
            "Profile catalogue registration requires the same world and a greater generation");
        smalls::Runtime::ScopedRoots roots{runtime, 1 + 2 * rule_catalogues_limit};
        std::vector<smalls::ProfileCatalogueExport> declarations;
        std::vector<smalls::Value> sources;
        const bool resolved = runtime.profile_rule_catalogues(declarations, sources, roots, error);
        require_with_context(resolved, error);
        std::vector<RuleCatalogueExport> exports;
        exports.reserve(declarations.size());
        for (const auto& declaration : declarations) {
            exports.push_back({declaration.name, declaration.source, declaration.fields, declaration.clients, declaration.language});
        }
        return freeze_rule_catalogues(runtime, world, generation, sources, exports, output, error);
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

void reset_rule_catalogues(std::span<RuleCatalogues> states)
{
    for (auto& state : states) {
        state = {};
    }
}

bool describe_rule_catalogue_manifests(std::span<const RuleCatalogues> input, std::span<const ViewContext> contexts,
    std::span<RuleCatalogueManifestView> output, std::string& error)
{
    ERRARE("[server/rules] describe manifests input {} contexts {} output {}", input.size(), contexts.size(), output.size());
    error.clear();
    try {
        require_with_context(input.size() == contexts.size() && input.size() == output.size()
                && input.size() <= rule_catalogues_limit,
            "Invalid rule manifest batch capacity");
        std::array<RuleCatalogueManifestView, rule_catalogues_limit> staged;
        for (size_t i = 0; i < input.size(); ++i) {
            require_with_context(input[i].world() == contexts[i].world, "Rule manifest context does not match the frozen world");
            staged[i] = {contexts[i], input[i].generation(), {input[i].catalogues().begin(), input[i].catalogues().end()}};
        }
        const bool valid = validate_rule_catalogue_manifests({staged.data(), input.size()}, error);
        require_with_context(valid, error);
        std::move(staged.begin(), staged.begin() + input.size(), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool capture_rule_catalogue_pages(const RuleCatalogues& input, smalls::PropsetClient client,
    std::span<const uint32_t> admitted, std::span<const RuleCatalogueRequest> requests,
    ViewContext context, uint64_t manifest_subscription, RuleCataloguePagesView& output, std::string& error)
{
    ERRARE("[server/rules] capture world {} generation {} subscription {} manifest {} requests {}",
        context.world, input.generation(), context.subscription, manifest_subscription, requests.size());
    error.clear();
    try {
        require_with_context(context.world == input.world() && !requests.empty() && requests.size() <= rule_catalogues_limit,
            "Invalid rule page context or request count");
        std::array<smalls::RecordPage, rule_catalogues_limit> pages;
        const bool captured = read_rule_catalogue_pages(input, client, admitted, requests, {pages.data(), requests.size()}, error);
        require_with_context(captured, error);
        RuleCataloguePagesView staged{context, input.generation(), manifest_subscription, {}};
        staged.pages.reserve(requests.size());
        for (size_t i = 0; i < requests.size(); ++i) {
            auto& page = pages[i];
            staged.pages.push_back({requests[i].catalogue, requests[i].page, std::move(page.integers),
                std::move(page.reals), std::move(page.booleans), std::move(page.strings)});
        }
        // This adapter has the frozen schema; validation is shared with receivers.
        const RuleCatalogueManifestView manifest{{input.world(), manifest_subscription, context.sequence}, input.generation(),
            {input.catalogues().begin(), input.catalogues().end()}};
        const bool valid = validate_rule_catalogue_pages(manifest, requests, staged, error);
        require_with_context(valid, error);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::server

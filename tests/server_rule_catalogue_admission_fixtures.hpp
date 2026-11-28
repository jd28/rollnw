#pragma once

#include <nw/kernel/Kernel.hpp>
#include <nw/server/view_subscriptions.hpp>
#include <nw/smalls/runtime.hpp>

namespace catalogue_admission_test {
inline bool configure(nw::server::ViewAuthority& authority, std::string& error, uint64_t generation = 1)
{
    using namespace nw::server;
    using nw::smalls::PropsetClient;
    auto& rt = nw::kernel::runtime();
    auto* module = rt.load_module_from_source("test.catalogue_admission", R"(
import core.array as A;
type Row { key: int; label: string; };
fn rows(): array!(Row) {
    var result: array!(Row) = {};
    for (var i = 0; i < 300; i += 1) { A.push(result, Row {key = i * 3, label = f"Choice {i}"}); }
    return result;
}
)");
    if (!module || !rt.get_or_compile_module(module)) { return false; }
    const auto result = rt.execute_script(module, "rows");
    if (!result.ok()) {
        error = result.error_message;
        return false;
    }
    nw::smalls::Runtime::ScopedRoots roots{rt};
    roots.add(result.value);
    const std::array<uint32_t, 2> fields{0, 1};
    const std::array exports{
        RuleCatalogueExport{"a_shared", 0, fields, PropsetClient::shared},
        RuleCatalogueExport{"b_toolset", 0, fields, PropsetClient::toolset},
        RuleCatalogueExport{"c_game", 0, fields, PropsetClient::game},
    };
    return freeze_rule_catalogues(rt, authority.world, generation, {&result.value, 1}, exports, authority.rule_catalogues, error);
}
inline nw::server::ViewReadGrant grant(const nw::server::ViewAuthority& authority, uint8_t client = 2)
{
    nw::server::ViewReadGrant result;
    result.capabilities = nw::server::read_rule_catalogues;
    result.catalogue_generation = authority.rule_catalogues.generation();
    result.catalogue_client = client;
    result.catalogues = {1, client == 1 ? 3u : 2u};
    return result;
}
inline nw::server::ViewInterestMessage manifest(uint64_t world, uint64_t request = 1)
{
    return {nw::server::ViewInterestOp::open, {nw::server::ViewKind::rule_catalogue_manifest, {world, 0, 0}}, request};
}
inline nw::server::ViewInterestMessage pages(const nw::server::ViewInterestMessage& parent, uint64_t request = 2)
{
    nw::server::ViewInterestMessage result{nw::server::ViewInterestOp::open,
        {nw::server::ViewKind::rule_catalogue_pages, {parent.key.context.world, 0, 0}}, request};
    result.catalogue_generation = parent.catalogue_generation;
    result.manifest_subscription = parent.key.context.subscription;
    result.catalogue_pages = {{parent.key.context.world, parent.catalogue_generation, 1, 0}};
    return result;
}
} // namespace catalogue_admission_test

#include <nw/formats/StaticTwoDA.hpp>
#include <nw/server/view_protocol.hpp>

#include <benchmark/benchmark.h>

#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace nw;
using namespace nw::server;

// Synthetic scaling fixture using the same shape as the codec contract tests.
// These object counts are workloads, not a measured distribution of live areas.
AreaViewSnapshot area(uint32_t count)
{
    AreaViewSnapshot result;
    result.context = {7, 9, 1};
    auto& view = result.view;
    view.area = ObjectHandle::from_ull((uint64_t(ObjectType::area) << 56) | (uint64_t{1} << 32) | 1);
    view.width = view.height = 16;
    view.tileset = "tcn01";
    view.tiles.resize(256);
    for (uint32_t i = 0; i < count; ++i) {
        ViewObject object;
        object.object = ObjectHandle::from_ull((uint64_t(ObjectType::creature) << 56) | (uint64_t{1} << 32) | (i + 2));
        object.position = {float(i % 16), float(i / 16), 0};
        object.models = {i, 1};
        object.appearance = 0;
        object.hold_animation = "pause1";
        view.objects.push_back(object);
        view.models.push_back({.model = "body", .plt_texture = "texture", .attach_to = "hand", .attach_from = "base"});
    }
    return result;
}

RuleCataloguePagesView catalogue(uint32_t count)
{
    // Real labels/icons from the committed fixture, placed in synthetic pages.
    std::ifstream file{std::filesystem::path{ROLLNW_TEST_SOURCE_DIR} / "tests/test_data/user/development/feat.2da", std::ios::binary};
    if (!file) { throw std::runtime_error("Cannot open catalogue benchmark fixture"); }
    const std::string text{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    ResourceData data;
    data.bytes.append(text.data(), text.size());
    StaticTwoDA table{std::move(data)};
    if (!table.is_valid() || table.rows() < 128 || table.column_index("LABEL") == StaticTwoDA::npos || table.column_index("ICON") == StaticTwoDA::npos) {
        throw std::runtime_error("Catalogue benchmark fixture requires 128 rows and LABEL/ICON columns");
    }
    RuleCataloguePagesView result{{7, 11, 1}, 9, 10};
    for (uint32_t p = 0; p < count; ++p) {
        RuleCataloguePageValues page{1, p};
        for (uint32_t i = 0; i < 128; ++i) {
            page.integers.push_back(int32_t(p * 128 + i));
            page.strings.emplace_back(table.get<std::string_view>(i, "LABEL").value_or(""));
        }
        for (uint32_t i = 0; i < 128; ++i) {
            page.strings.emplace_back(table.get<std::string_view>(i, "ICON").value_or(""));
        }
        result.pages.push_back(std::move(page));
    }
    return result;
}

template <typename Snapshot, typename Encode, typename Decode>
void measure(benchmark::State& state, const Snapshot& source, bool decoding, Encode encode, Decode decode)
{
    std::string bytes, error;
    if (!encode(std::span{&source, 1}, std::span{&bytes, 1}, error)) {
        state.SkipWithError(error.c_str());
        return;
    }
    const auto size = bytes.size();
    const std::string_view wire{bytes};
    Snapshot decoded;
    if (!decode(std::span{&wire, 1}, std::span{&decoded, 1}, error)) {
        state.SkipWithError(error.c_str());
        return;
    }
    // Select once, outside the measured loop. Include owned-output allocation
    // and replacement on every iteration, as the production batch APIs do.
    if (decoding) {
        for (auto _ : state) {
            if (!decode(std::span{&wire, 1}, std::span{&decoded, 1}, error)) {
                state.SkipWithError(error.c_str());
                break;
            }
            benchmark::DoNotOptimize(decoded);
        }
    } else {
        std::string encoded;
        for (auto _ : state) {
            if (!encode(std::span{&source, 1}, std::span{&encoded, 1}, error)) {
                state.SkipWithError(error.c_str());
                break;
            }
            benchmark::DoNotOptimize(encoded);
        }
    }
    state.counters["wire_bytes"] = double(size);
    state.SetBytesProcessed(state.iterations() * int64_t(size));
}

void AreaEncode(benchmark::State& state) { measure(state, area(uint32_t(state.range(0))), false, encode_area_views, decode_area_views); }
void AreaDecode(benchmark::State& state) { measure(state, area(uint32_t(state.range(0))), true, encode_area_views, decode_area_views); }
void CatalogueEncode(benchmark::State& state) { measure(state, catalogue(uint32_t(state.range(0))), false, encode_rule_catalogue_pages, decode_rule_catalogue_pages); }
void CatalogueDecode(benchmark::State& state) { measure(state, catalogue(uint32_t(state.range(0))), true, encode_rule_catalogue_pages, decode_rule_catalogue_pages); }

BENCHMARK(AreaEncode)->Arg(128)->Arg(4096);
BENCHMARK(AreaDecode)->Arg(128)->Arg(4096);
BENCHMARK(CatalogueEncode)->Arg(1)->Arg(16);
BENCHMARK(CatalogueDecode)->Arg(1)->Arg(16);
} // namespace

BENCHMARK_MAIN();

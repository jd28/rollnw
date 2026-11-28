#pragma once

#include <nw/server/view_interest.hpp>

#include <array>

namespace nw::toolset {

// Installed consumer roles and field layouts; never wire tags or received UI.
enum class PreviewRecordRole : uint8_t { setup,
    models,
    lights,
    entries };
struct PreviewRecordBinding {
    PreviewRecordRole role = PreviewRecordRole::setup;
    std::string source;
    std::vector<std::string> columns;
    bool operator==(const PreviewRecordBinding&) const = default;
};
struct PreviewRecordColumn {
    smalls::DataValueType type;
    uint32_t extent = 1;
};
struct PreviewRecordShape {
    std::span<const PreviewRecordColumn> columns;
    uint32_t parameters = 0;
};
struct PreviewRecordSource {
    uint32_t view = 0;
    std::array<uint32_t, 13> columns{};
};

// One to four call-scoped shapes: setup, optional models/lights/gallery entries. Bindings and
// resolved offsets are owned. Empty installed declarations disable the feature;
// malformed shapes/metadata preserve output with contextual diagnostics.
bool load_preview_record_bindings(smalls::Runtime& runtime, std::string_view module,
    std::string_view hook, std::span<const PreviewRecordShape> shapes,
    std::vector<PreviewRecordBinding>& output, std::string& error);
bool resolve_preview_record_sources(std::span<const PreviewRecordBinding> bindings,
    const server::PropsetManifest& manifest, std::span<const PreviewRecordShape> shapes,
    std::span<PreviewRecordSource> output, std::string& error);

} // namespace nw::toolset

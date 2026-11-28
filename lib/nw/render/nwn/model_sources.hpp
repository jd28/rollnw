#pragma once

#include <nw/resources/assets.hpp>

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nw::render::nwn {

struct NwnMeshSources {
    uint32_t node = 0;
    // First available MTR wins: materialname, texture0, bitmap. Empty candidates
    // are ignored. Retain order even when names repeat.
    std::array<std::string, 3> materials;
    std::string bitmap;
    // Normalized upload/presence key. Raster analysis and TXI retain bitmap.
    std::string texture;
    // Hidden tile geometry is rendered only if its original bitmap is present.
    bool requires_bitmap = false;
};

struct NwnEmitterSources {
    uint32_t node = 0;
    std::string texture, model;
    bool mesh = false; // Resolved particle import mode; beams still use texture.
};

struct NwnModelSources {
    std::string model, supermodel;
    std::vector<NwnMeshSources> meshes;
    std::vector<NwnEmitterSources> emitters;
};

struct NwnMaterialSources {
    std::optional<std::string> diffuse_texture, normal_texture, specular_texture;
    std::optional<std::string> roughness_texture, emissive_texture;
};

// Cold batch decode of complete MDL files, never resource lookup or recursive
// dependency loading. Count mismatch, invalid identity/type or empty bytes reject
// before consumption. Parsing consumes input bytes (also on failure); output is
// replaced only after the whole batch succeeds. Empty batches succeed.
// Outputs own names across kernel/service replacement. They describe direct
// candidates, not acquired assets: the caller still resolves material/texture
// alternatives, palettes and missing-source behavior before scene installation.
// Source syntax is parsed normally, including geometry. Caller admission bounds
// bytes/counts; this adds no transport cap or guarantee of bounded parser memory.
// Input Resource identities borrow the current Strings service during the call.
[[nodiscard]] bool decode_nwn_model_sources(std::span<ResourceData> input,
    std::span<NwnModelSources> output, std::string& diagnostic);

// Borrowed MTR text for the call; owned output and atomic batch publication.
// Shares the importer's tolerant parser: unknown directives and invalid values,
// including null texture directives, are ignored. No resource/GPU access.
[[nodiscard]] bool decode_nwn_material_sources(std::span<const std::string_view> input,
    std::span<NwnMaterialSources> output, std::string& diagnostic);

} // namespace nw::render::nwn

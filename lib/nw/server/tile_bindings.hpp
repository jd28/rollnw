#pragma once

#include "../objects/AreaTileFields.hpp"

#include "../smalls/propset_views.hpp"

namespace nw::smalls {
struct Runtime;
}
namespace nw::server {

struct TileFieldDescription {
    std::string schema, field;
    smalls::TileIntegerDomain domain;
    bool operator==(const TileFieldDescription&) const = default;
};
struct TileFieldTarget {
    ObjectHandle owner{};
    uint32_t tile = 0, field = 0; // One-based field ID under the binding context.
    auto operator<=>(const TileFieldTarget&) const = default;
};
class TileBindings {
public:
    uint64_t world() const noexcept { return world_; }
    uint64_t generation() const noexcept { return generation_; }
    std::span<const TileFieldDescription> fields() const noexcept { return fields_; }

private:
    friend bool declare_tile_fields(smalls::Runtime&, uint64_t, uint64_t,
        std::span<const smalls::TileFieldDefinition>, TileBindings&, std::string&);
    friend bool current_tile_bindings(const smalls::Runtime&, const TileBindings&, std::string&);
    friend bool resolve_tile_fields(const smalls::Runtime&, const TileBindings&,
        std::span<const TileFieldTarget>, std::span<AreaTileFieldTarget>, std::string&);
    uint64_t world_ = 0, generation_ = 0, service_generation_ = 0, runtime_generation_ = 0;
    std::vector<TileFieldDescription> fields_;
    std::vector<AreaTileField> storage_;
};

// <=10 declarations, 1..256 UTF-8 bytes/name, <=16 KiB owned compiled metadata.
// Sorted one-based IDs, unique names/destinations; default native domains.
// Failure preserves output. No object reads, permission or profile policy calls.
bool declare_tile_fields(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const smalls::TileFieldDefinition> input, TileBindings& output, std::string& error);
bool current_tile_bindings(const smalls::Runtime& runtime, const TileBindings& bindings, std::string& error);

// <=16384 requests, matching output capacity. Input order retained; repeated
// reads allowed. Resolves metadata only, not owner existence, grid shape or scope.
// Callers must check world/generation and sort native assignments for preparation.
// Any failure preserves the entire output. No transient pointers are returned.
bool resolve_tile_fields(const smalls::Runtime& runtime, const TileBindings& bindings,
    std::span<const TileFieldTarget> input, std::span<AreaTileFieldTarget> output, std::string& error);

} // namespace nw::server

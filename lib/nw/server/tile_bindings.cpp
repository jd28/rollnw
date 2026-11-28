#include "tile_bindings.hpp"

#include "../kernel/Kernel.hpp"
#include "../smalls/runtime.hpp"
#include "../util/error_context.hpp"
#include "../util/utf8.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <tuple>

namespace nw::server {
using smalls::TileFieldDefinition;
using smalls::TileIntegerDomain;
namespace {
constexpr size_t field_count = static_cast<size_t>(AreaTileField::invalid);
constexpr size_t metadata_limit = 16384;
bool name(std::string_view value)
{
    return !value.empty() && value.size() <= 256 && value.find('\0') == value.npos && string::valid_utf8(value);
}
}

bool current_tile_bindings(const smalls::Runtime& runtime, const TileBindings& bindings, std::string& error)
{
    ERRARE("[server/tile-bindings] world={} generation={}", bindings.world_, bindings.generation_);
    try {
        require_with_context(kernel::services().get<smalls::Runtime>() == &runtime
                && bindings.world_ && bindings.generation_ && bindings.runtime_generation_
                && bindings.service_generation_ == kernel::services().generation()
                && bindings.runtime_generation_ == runtime.propset_generation(),
            "Tile bindings require the original active Runtime and service generation");
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool declare_tile_fields(smalls::Runtime& runtime, uint64_t world, uint64_t generation,
    std::span<const TileFieldDefinition> input, TileBindings& output, std::string& error)
{
    ERRARE("[server/tile-bindings] declare world={} generation={} fields={}", world, generation, input.size());
    try {
        require_with_context(world && generation && kernel::services().get<smalls::Runtime>() == &runtime
                && runtime.propset_generation(),
            "Tile declarations require an active Runtime and nonzero context");
        require_with_context(input.size() <= field_count, "Tile declarations exceed native field count");
        std::array<uint32_t, field_count> indices{};
        std::iota(indices.begin(), indices.end(), 0u);
        auto order = std::span{indices}.first(input.size());
        // Validate names before sorting caller-supplied strings.
        for (const auto& row : input) {
            require_with_context(name(row.schema) && name(row.field), "Tile field names must contain 1..256 UTF-8 bytes without NUL");
        }
        std::ranges::sort(order, [&](uint32_t a, uint32_t b) {
            return std::tie(input[a].schema, input[a].field) < std::tie(input[b].schema, input[b].field);
        });
        TileBindings staged;
        staged.world_ = world;
        staged.generation_ = generation;
        staged.service_generation_ = kernel::services().generation();
        staged.runtime_generation_ = runtime.propset_generation();
        staged.fields_.reserve(input.size());
        staged.storage_.reserve(input.size());
        size_t bytes = staged.fields_.capacity() * sizeof(TileFieldDescription) + staged.storage_.capacity() * sizeof(AreaTileField);
        require_with_context(bytes <= metadata_limit, "Compiled tile metadata exceeds 16 KiB");
        for (auto index : order) {
            const auto& row = input[index];
            ERRARE("[server/tile-bindings] schema='{}' field='{}' storage={}", std::string_view{row.schema}, std::string_view{row.field}, int(row.storage));
            require_with_context(row.storage < AreaTileField::invalid, "Unknown native tile storage selector");
            require_with_context(std::ranges::find(staged.storage_, row.storage) == staged.storage_.end(), "Duplicate native tile destination");
            require_with_context(staged.fields_.empty() || staged.fields_.back().schema != row.schema
                    || staged.fields_.back().field != row.field,
                "Duplicate public tile field");
            const TileIntegerDomain native = row.storage < AreaTileField::animloop1 ? TileIntegerDomain{} : TileIntegerDomain{0, UINT8_MAX};
            const auto domain = row.domain.value_or(native);
            require_with_context(domain.minimum >= native.minimum && domain.maximum <= native.maximum
                    && domain.minimum <= domain.maximum,
                "Tile field domain exceeds native storage or is empty");
            TileFieldDescription description{row.schema, row.field, domain};
            const auto cost = description.schema.capacity() + description.field.capacity() + 2;
            require_with_context(cost <= metadata_limit - bytes, "Compiled tile names exceed 16 KiB");
            bytes += cost;
            staged.fields_.push_back(std::move(description));
            staged.storage_.push_back(row.storage);
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool resolve_tile_fields(const smalls::Runtime& runtime, const TileBindings& bindings,
    std::span<const TileFieldTarget> input, std::span<AreaTileFieldTarget> output, std::string& error)
{
    ERRARE("[server/tile-bindings] resolve {} fields", input.size());
    try {
        const bool current = current_tile_bindings(runtime, bindings, error);
        require_with_context(current, error);
        require_with_context(input.size() <= area_tile_fields_limit && input.size() == output.size(), "Invalid tile resolution capacity");
        std::vector<AreaTileFieldTarget> staged;
        staged.reserve(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/tile-bindings] row={} owner={} tile={} field={}", i, row.owner.to_ull(), row.tile, row.field);
            require_with_context(row.owner.type == ObjectType::area && row.field && row.field <= bindings.storage_.size(), "Invalid Area target or public tile field ID");
            staged.push_back({row.owner, row.tile, bindings.storage_[row.field - 1]});
        }
        std::ranges::copy(staged, output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}
} // namespace nw::server

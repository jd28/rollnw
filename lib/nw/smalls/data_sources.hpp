#pragma once

#include "../util/content_receipt.hpp"
#include "script_sources.hpp"
#include "types.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace nw::smalls {

struct DataSpec;
struct DataSourceBatch;

inline constexpr size_t data_sources_configs_limit = 128;
inline constexpr size_t data_sources_resources_limit = 4096;
inline constexpr size_t data_sources_bytes_limit = 1024 * 1024;

enum class DataSourceLayer : uint8_t { active,
    base };

struct DataResourceReceipt {
    std::string resource, reference_column; // Empty column denotes primary input.
    DataSourceLayer layer = DataSourceLayer::active;
    bool valid = false; // Invalid + zero bytes means missing/empty input.
    ContentReceipt source;
    bool operator==(const DataResourceReceipt&) const = default;
};

enum class ConfigSourceKind : uint8_t { structured,
    script };

struct ConfigScriptEntry {
    uint32_t script = 0; // Index into the owned compiled closure.
    int32_t index = -1;  // Nonnegative array index; later members win duplicates.
    bool operator==(const ConfigScriptEntry&) const = default;
};

struct DataSourceDescription {
    std::string config_path, entry_type;
    ConfigSourceKind kind = ConfigSourceKind::structured;
    // Structured inputs; empty for script configs.
    ContentReceipt specification; // Versioned effective-spec projection, no paths.
    std::vector<DataResourceReceipt> resources;
    // Script inputs; empty for structured configs. Members preserve sorted
    // discovery order, including overwritten indices. Actual compiled wrappers
    // include their original imports/preludes, not freshly read file contents.
    ScriptSources scripts;
    std::vector<ConfigScriptEntry> entries;
    bool operator==(const DataSourceDescription&) const = default;
};

struct DataSourceSelection {
    const DataSpec* spec = nullptr;
    const DataSourceBatch* sources = nullptr;
};

struct ConfigSourceSelection {
    std::string_view path;
    TypeID type = invalid_type_id; // Local lookup only; never copied to output.
};

// Cold owner-thread batches borrowing existing, move-only loaded inputs. No
// resource demand, VM access or executable code. Output is owned, name-sorted
// within each row and preserves the input config order. Atomic failure.
// <=128 configs, <=4096 resource slots, <=1 MiB owned metadata across the batch;
// names <=256 bytes, spec projection separately bounded to 4096 entries/1 MiB.
// Records inputs only; does not prove current mutable VM values or compatibility.
bool describe_data_sources(std::span<const DataSourceSelection> input,
    std::span<DataSourceDescription> output, std::string& error);

} // namespace nw::smalls

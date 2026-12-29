# Read and write game data

Choose [native JSON](#native-json) for a rollnw project. Use GFF for
structured NWN files such as a creature blueprint (`.utc`) or the objects
placed in an area (`.git`). For lookup by name, see [resources](resources.md).

## GFF fields

A GFF struct contains fields with labels up to 16 bytes. Field types include
signed and unsigned integers, floats, doubles, strings, resource references,
localized strings and byte arrays. A field can also hold a struct or a list
of structs. Choose an explicit C++ integer width when building fields.

```cpp
#include <nw/serialization/GffBuilder.hpp>

bool write_sample(const std::filesystem::path& path)
{
    nw::GffBuilder builder{"GFF"};
    builder.top.add_field("DATA", uint32_t{9});
    auto& rows = builder.top.add_list("LIST");
    rows.push_back(1).add_field("Rank", uint8_t{3});
    builder.top.add_struct("STRUCT", 42).add_field("Value", int32_t{12});
    builder.build();
    return builder.write_to(path);
}
```

Finish all fields before calling `build()`. Check the result of `write_to`.
To read a file, create a [Gff](../serialization/Gff.hpp), check `valid()`
and inspect `toplevel()`. See the [round-trip tests](../../../tests/serial_gff.cpp).

## Serialization profiles

The [serialization profile](../serialization/Serialization.hpp) distinguishes
a reusable blueprint from an instance placed in an area. The enum also
includes `savegame`. For a running server, use
[live checkpoints](../../../tools/server/DEVELOPMENT.md#live-checkpoints).

## Native JSON

[Importing a module](../../../tools/client/docs/editing.md#command-line-import)
writes native resources and combines area data into CAF files. See a
[creature blueprint](../../../tests/test_data/renderer/equipped_bow/pause_test_arch.utc.json)
and an [item blueprint](../../../tests/test_data/renderer/equipped_bow/pause_test_bow.uti.json)
for complete examples.

The [GFF-to-JSON converter](../serialization/gff_conversion.hpp) preserves
GFF fields and types for inspection. The native project files follow the
object's own schema.

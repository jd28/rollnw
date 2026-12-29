# Read NWN files

Choose a reader based on the data you need. To find a file inside a module
or a hak, start with [resource lookup](resources.md).

| Content | Reader or guide |
| --- | --- |
| 2DA rows and columns | [TwoDA](../formats/TwoDA.hpp) or [StaticTwoDA](../formats/StaticTwoDA.hpp) |
| Creatures, items and other structured data | [GFF and JSON](serialization.md) |
| Conversations, quest entries and factions | [Dialog](../formats/Dialog.hpp), [Journal](../formats/Journal.hpp), [Faction](../formats/Faction.hpp) |
| INI settings and SET tilesets | [Ini](../formats/Ini.hpp) and [Tileset](../formats/Tileset.hpp) |
| Images, palette layers and texture settings | [Image](../formats/Image.hpp), [Plt](../formats/Plt.hpp), [Txi](../formats/Txi.hpp) |
| MDL model and animation data | [NWN model conversion](../render/docs/nwn_model_conversion.md) |
| TLK talk tables | [Localized text](text.md) |

## Read a 2DA cell

Open the table, check that it loaded and read a typed value by row and
column. Handle a missing value before using it.

```cpp
#include <nw/formats/TwoDA.hpp>

std::optional<int32_t> first_feat(const std::filesystem::path& path)
{
    nw::TwoDA table{path};
    if (!table.is_valid() || table.rows() == 0) { return std::nullopt; }
    return table.get<int32_t>(0, "FEAT");
}
```

The example expects a numeric `FEAT` column. The [table tests](../../../tests/formats_twoda.cpp)
show named and numbered columns, missing values and edits.

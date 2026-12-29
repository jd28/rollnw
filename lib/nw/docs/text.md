# Text and localization

Use UTF-8 for ordinary strings in rollnw. Convert legacy NWN text at the
file boundary with [the encoding helpers](../i18n/conversion.hpp).
Keep native filesystem paths in `std::filesystem::path`.

For missing glyphs or incorrectly shaped dialogue in the client, check
[fonts and multilingual support](../../../tools/client/docs/settings.md#multilingual-dialogue).

## Legacy text encodings

`nw::Language::encoding` returns the encoding for a language or an empty
view for an unknown ID. These are the [library's mappings](../i18n/Language.cpp).

| Language | Encoding |
| --- | --- |
| English, French, German, Italian, Spanish | CP1252 |
| Polish | CP1250 |
| Korean | CP949 |
| Simplified Chinese | CP936 |
| Traditional Chinese | CP950 |
| Japanese | CP932 |

## Localized strings

A [LocString](../i18n/LocString.hpp) can refer to a talk table entry or
carry its own text. The [Strings service](../kernel/Strings.hpp) resolves
text against dialog and custom talk tables. It also interns repeated values.

```cpp
#include <nw/kernel/Strings.hpp>

auto watch_tag()
{
    return nw::kernel::strings().intern("WATCH_SCOUT");
}
```

Call this after [kernel startup](kernel.md). See the
[string tests](../../../tests/kernel_strings.cpp) for lookup examples.

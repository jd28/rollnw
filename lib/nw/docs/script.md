# Inspect NWScript

Use the NWScript parser to read existing `.nss` files, follow includes
and type-check declarations. For new game rules, [start with Smalls](../smalls/docs/index.md).

## Parse a file

[Start the kernel](kernel.md) if the script needs installed game resources.
Keep the context alive for the lifetime of each script that uses it.

```cpp
#include <nw/script/Nss.hpp>

void inspect_script(const std::filesystem::path& path)
{
    nw::script::Context context;
    nw::script::Nss script{path, &context};
    script.parse();
    script.process_includes();
    auto dependencies = script.dependencies();
    script.resolve();
}
```

Check the [Nss interface](../script/Nss.hpp) for diagnostics and the
resolved syntax tree. The [parser tests](../../../tests/script_nss.cpp)
show how to inspect declarations and include dependencies without
executing the script.

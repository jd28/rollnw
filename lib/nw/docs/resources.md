# Find a resource

A resource has a name (`Resref`) and a file type. For example,
`nw_chicken.utc` identifies a creature blueprint. After
[starting the kernel](kernel.md), ask the resource manager to search
the mounted containers.

```cpp
#include <nw/kernel/Kernel.hpp>
#include <nw/resources/ResourceManager.hpp>

bool has_chicken()
{
    const nw::Resource creature{nw::Resref{"nw_chicken"}, nw::ResourceType::utc};
    return nw::kernel::resman().contains(creature);
}
```

Use `demand(creature)` to read the bytes. For an editable creature, use
the [object manager](objects.md). To check a family of file types, use
`nw::ResourceType::check_category(nw::ResourceType::texture, type)`.

## Names and paths

`Resref` lowercases and interns a name. Its maximum length is 4096 bytes.
An oversized name logs an error and produces an empty reference. Pass
actual filesystem paths with their original case. Use a filesystem path
for a directory on disk and a resource name for a lookup in a container.

For a [static directory](../resources/StaticDirectory.cpp), the presence
of `package.json` at the root changes how names are formed. Given
`my_pack/test/cloth028.UTI`, the name is `cloth028` in a regular
directory and `my_pack/test/cloth028` when `my_pack/package.json`
exists. Both have the UTI type.

## Containers

The manager reads directory, ERF, KEY and ZIP containers. Static
containers assume their files stay unchanged while mounted. For direct
archive inspection, [Erf](../resources/Erf.hpp) exposes `valid()`,
`size()` and `visit()`. See the [resource tests](../../../tests/resources.cpp)
for examples.

The library does not mount nwsync or interpret the game's `HAK:` and
`HD0:` path aliases. Configure [installation and user directories](../../../docs/build.md#game-data)
explicitly when needed. If your application uses values from game settings
files such as `settings.tml`, read them before configuring the kernel.

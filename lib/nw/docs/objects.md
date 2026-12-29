# Runtime objects

Use the [object manager](../objects/ObjectManager.hpp) to load, find
and destroy objects. To read bytes without creating an object, use
[resource lookup](resources.md).

## Load a creature

After [starting game services](kernel.md), pass the path to a creature
blueprint. Handle a failed load before accessing the creature.

```cpp
#include <nw/objects/ObjectManager.hpp>

void inspect_creature(const std::filesystem::path& path)
{
    auto& objects = nw::kernel::objects();
    auto* creature = objects.load_file<nw::Creature>(path);
    if (!creature) { return; }

    // Read the creature here.
    objects.destroy(creature->handle());
}
```

The service owns the object. Stop using the pointer after destruction
or a service restart. See [object manager tests](../../../tests/kernel_objects.cpp).

## Runtime handles

An `ObjectID` indexes a slot that can be reused. An
[ObjectHandle](../objects/ObjectHandle.hpp) combines that ID with an
8-bit type and a 24-bit version. A stored handle only resolves while
all three match the current slot. Keep long-lived game data in
[profile properties](../smalls/docs/propset-architecture.md).

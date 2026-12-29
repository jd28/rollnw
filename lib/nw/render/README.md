# nw::render

The renderer draws models, terrain, lights and effects in the client
and the [mudl viewer](../../../tools/mudl/README.md). To inspect an asset
before changing the renderer, open it in mudl and use **F** to frame it.

- [Import an NWN model](docs/nwn_model_conversion.md) or [trace a glTF asset](docs/gltf.md).
- [Follow a particle effect](docs/particle_system.md) or [preview the weather](docs/weather.md).
- [Trace model draws](docs/prepared_model_draws.md) down to the [graphics API](../gfx/README.md).
- [Check when cached resources are released](runtime.md#render-asset-cache-lifecycle).

## From model to frame

NWN and glTF models share a rendering path. The importer produces a model
with materials and animations. The renderer uploads it, applies each
instance's pose and prepares draw lists for the graphics backend.

[Follow a frame](runtime.md) · [Lighting and shadows](runtime.md#lighting-shadows-and-fog) · [Viewer sessions](runtime.md#viewer-layer)

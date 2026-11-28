#pragma once

#include <RmlUi/Core.h>

#include <vector>

namespace nw::test {
class NullRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override { return 1; }
    void RenderGeometry(Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override { }
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override { }
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions,
        const Rml::String& source) override
    {
        dimensions = {1, 1};
        loaded_textures.push_back(source);
        return next_texture++;
    }
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte>, Rml::Vector2i) override { return 0; }
    void ReleaseTexture(Rml::TextureHandle texture) override
    {
        released_textures.push_back(texture);
    }
    void EnableScissorRegion(bool) override { }
    void SetScissorRegion(Rml::Rectanglei) override { }

    Rml::TextureHandle next_texture = 1;
    std::vector<Rml::String> loaded_textures;
    std::vector<Rml::TextureHandle> released_textures;
};
} // namespace nw::test

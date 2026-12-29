#include "dialogue_text.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/MeshUtilities.h>

#ifdef ROLLNW_WITH_PANGO
#include <pango/pangocairo.h>
#endif

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace nw::toolset {

#ifdef ROLLNW_WITH_PANGO
namespace {

// One immutable paragraph per Rml element. Pango owns the shaped runs and
// handles font fallback, word breaks and bidi reordering for each visual line.
// Only the visible slices need GPU textures, even for a very long speech.
class DialogueText final : public Rml::Element {
public:
    explicit DialogueText(const Rml::String& tag_name)
        : Element(tag_name)
    {
    }

private:
    static constexpr int slice_height = 512;
    struct Slice {
        Rml::CallbackTexture texture;
        Rml::Geometry geometry;
    };
    std::unique_ptr<PangoLayout, decltype(&g_object_unref)> layout_{nullptr, g_object_unref};
    std::vector<Slice> slices_;
    Rml::ColourbPremultiplied color_{};
    int width_ = 0;
    int height_ = 0;
    float size_ = 0;

    void OnResize() override
    {
        const int width = std::clamp(static_cast<int>(GetBox().GetSize().x), 0, 4096);
        const auto& style = GetComputedValues();
        const float size = std::clamp(style.font_size(), 1.0f, 128.0f);
        if (!width || (width == width_ && size == size_)) { return; }
        width_ = width;
        size_ = size;
        slices_.clear();
        if (!layout_) {
            auto* context = pango_font_map_create_context(pango_cairo_font_map_get_default());
            layout_.reset(pango_layout_new(context));
            g_object_unref(context);
            const auto text = GetAttribute<Rml::String>("value", "");
            pango_layout_set_text(layout_.get(), text.c_str(), static_cast<int>(text.size()));
            pango_layout_set_wrap(layout_.get(), PANGO_WRAP_WORD_CHAR);
            auto* container = GetParentNode();
            if (container && container->IsClassSet("live_hud_choice_text") && container->GetParentNode()) {
                container->GetParentNode()->SetClass("rtl", pango_layout_get_direction(layout_.get(), 0) == PANGO_DIRECTION_RTL);
            }
        }
        auto* font = pango_font_description_from_string("Sans");
        pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
        pango_font_description_set_weight(font, static_cast<PangoWeight>(style.font_weight()));
        pango_layout_set_font_description(layout_.get(), font);
        pango_font_description_free(font);
        pango_layout_set_width(layout_.get(), width * PANGO_SCALE);
        pango_layout_set_alignment(layout_.get(), style.text_align() == Rml::Style::TextAlign::Center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
        pango_layout_get_pixel_size(layout_.get(), nullptr, &height_);
        slices_.resize((height_ + slice_height - 1) / slice_height);
        SetProperty(Rml::PropertyId::Height, Rml::Property(static_cast<float>(height_), Rml::Unit::PX));
    }

    bool rasterize(const Rml::CallbackTextureInterface& upload, int top, int height)
    {
        std::vector<Rml::byte> rgba(size_t(width_) * height * 4);
        auto* surface = cairo_image_surface_create_for_data(rgba.data(), CAIRO_FORMAT_ARGB32, width_, height, width_ * 4);
        auto* cr = cairo_create(surface);
        cairo_translate(cr, 0, -top);
        // Premultiplied white has identical RGBA and native ARGB32 bytes.
        cairo_set_source_rgba(cr, 1, 1, 1, 1);
        pango_cairo_show_layout(cr, layout_.get());
        cairo_surface_flush(surface);
        const bool valid = cairo_status(cr) == CAIRO_STATUS_SUCCESS && cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS;
        cairo_destroy(cr);
        cairo_surface_destroy(surface);
        return valid && upload.GenerateTexture({rgba.data(), rgba.size()}, {width_, height});
    }

    void OnRender() override
    {
        auto* renderer = GetRenderManager();
        if (!renderer || slices_.empty()) { return; }
        const auto& style = GetComputedValues();
        const auto color = style.color().ToPremultiplied(style.opacity());
        const auto origin = GetAbsoluteOffset().Round();
        const int origin_y = static_cast<int>(origin.y);
        const auto clip = renderer->GetScissorRegion();
        if (color != color_) {
            for (auto& slice : slices_) {
                slice.geometry = {};
            }
            color_ = color;
        }
        for (int top = 0; top < height_; top += slice_height) {
            const int height = std::min(slice_height, height_ - top);
            if (clip.Valid() && (origin_y + top >= clip.p1.y || origin_y + top + height <= clip.p0.y)) { continue; }
            auto& slice = slices_[top / slice_height];
            if (!slice.texture) {
                // The element owns each callback texture and releases it before its layout.
                slice.texture = renderer->MakeCallbackTexture([this, top, height](const auto& upload) {
                    return rasterize(upload, top, height);
                });
            }
            if (!slice.geometry) {
                Rml::Mesh mesh;
                Rml::MeshUtilities::GenerateQuad(mesh, {0, float(top)}, {float(width_), float(height)}, color_, {0, 0}, {1, 1});
                slice.geometry = renderer->MakeGeometry(std::move(mesh));
            }
            slice.geometry.Render(origin, slice.texture);
        }
    }
};

} // namespace
#endif

void register_dialogue_text()
{
#ifdef ROLLNW_WITH_PANGO
    static Rml::ElementInstancerGeneric<DialogueText> instancer;
    Rml::Factory::RegisterElementInstancer("dialogue-text", &instancer);
#endif
}

bool needs_dialogue_layout(std::string_view text)
{
#ifdef ROLLNW_WITH_PANGO
    return std::ranges::any_of(text, [](unsigned char ch) { return ch >= 0x80; });
#else
    (void)text;
    return false;
#endif
}

std::string dialogue_text(std::string_view text)
{
    const auto escaped = Rml::StringUtilities::EncodeRml(std::string{text});
#ifdef ROLLNW_WITH_PANGO
    if (needs_dialogue_layout(text)) {
        if (!g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr)) { return "&#xfffd;"; }
        return "<dialogue-text value=\"" + escaped + "\"/>";
    }
#endif
    return escaped;
}

} // namespace nw::toolset

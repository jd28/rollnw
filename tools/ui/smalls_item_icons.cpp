#include "smalls_item_icons.hpp"

#include <nw/formats/Image.hpp>
#include <nw/formats/Plt.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectList.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/view_data.hpp>

#include <absl/container/flat_hash_set.h>
#include <absl/strings/str_cat.h>

#include <algorithm>

namespace nw::toolset {
namespace {

bool load_icon_layer(const ObjectItemIconLayer& layer, RmlGeneratedTexture& output)
{
    if (layer.resource.empty()) {
        return false;
    }
    if ((layer.flags & ObjectItemIconFlags::plt) != 0) {
        auto data = kernel::resman().demand(Resource{layer.resource, ResourceType::plt});
        if (data.bytes.size() == 0) {
            return false;
        }
        const Plt plt{std::move(data)};
        const Image image{plt, layer.plt_colors};
        return copy_image_rgba(image, true, output);
    }

    auto data = kernel::resman().demand_in_order(
        layer.resource, {ResourceType::dds, ResourceType::tga});
    if (data.bytes.size() == 0) {
        return false;
    }
    const Image image{std::move(data), false};
    return copy_image_rgba(image, image.is_bio_dds(), output);
}

bool load_fallback_icon(
    std::span<const ObjectItemIconLayer> layers, RmlGeneratedTexture& output)
{
    const auto fallback = std::find_if(layers.begin(), layers.end(), [](const auto& row) {
        return (row.flags & ObjectItemIconFlags::allow_default) != 0
            && !row.fallback.empty();
    });
    if (fallback == layers.end()) {
        return false;
    }
    auto data = kernel::resman().demand_in_order(
        fallback->fallback, {ResourceType::dds, ResourceType::tga});
    if (data.bytes.size() == 0) {
        return false;
    }
    const Image image{std::move(data), false};
    return copy_image_rgba(image, image.is_bio_dds(), output);
}

bool composite_over(RmlGeneratedTexture& destination, const RmlGeneratedTexture& source)
{
    if (destination.width != source.width || destination.height != source.height
        || destination.rgba.size() != source.rgba.size()) {
        return false;
    }
    for (size_t index = 0; index < destination.rgba.size(); index += 4) {
        const uint32_t source_alpha = source.rgba[index + 3];
        const uint32_t destination_alpha = destination.rgba[index + 3];
        const uint32_t inverse_source_alpha = 255 - source_alpha;
        const uint32_t output_alpha = source_alpha
            + (destination_alpha * inverse_source_alpha + 127) / 255;
        for (size_t channel = 0; channel < 3; ++channel) {
            const uint32_t numerator = source.rgba[index + channel] * source_alpha
                + (destination.rgba[index + channel] * destination_alpha
                          * inverse_source_alpha
                      + 127)
                    / 255;
            destination.rgba[index + channel] = output_alpha == 0
                ? 0
                : static_cast<uint8_t>((numerator + output_alpha / 2) / output_alpha);
        }
        destination.rgba[index + 3] = static_cast<uint8_t>(output_alpha);
    }
    return true;
}

std::string icon_source(std::span<const ObjectItemIconLayer> layers)
{
    std::string result = "rollnw-item-icon://v1/";
    absl::StrAppend(&result, kernel::resman().generation());
    for (const auto& layer : layers) {
        absl::StrAppend(&result, "/", layer.resource.view(), ",", layer.fallback.view(),
            ",", layer.part, ",", static_cast<uint32_t>(layer.flags));
        for (const uint8_t color : layer.plt_colors.data) {
            absl::StrAppend(&result, ",", static_cast<uint32_t>(color));
        }
    }
    return result;
}

bool build_icon(
    std::span<const ObjectItemIconLayer> layers, RmlGeneratedTexture& output)
{
    if (layers.empty()) {
        return false;
    }
    bool have_layer = false;
    for (const auto& layer : layers) {
        RmlGeneratedTexture decoded;
        if (!load_icon_layer(layer, decoded)) {
            return load_fallback_icon(layers, output);
        }
        if (!have_layer) {
            output = std::move(decoded);
            have_layer = true;
        } else if (!composite_over(output, decoded)) {
            return load_fallback_icon(layers, output);
        }
    }
    return have_layer || load_fallback_icon(layers, output);
}

void measure_visible_bounds(RmlGeneratedTexture& texture)
{
    uint32_t min_x = texture.width;
    uint32_t min_y = texture.height;
    uint32_t max_x = 0;
    uint32_t max_y = 0;
    bool found = false;
    for (uint32_t y = 0; y < texture.height; ++y) {
        for (uint32_t x = 0; x < texture.width; ++x) {
            const size_t alpha = (static_cast<size_t>(y) * texture.width + x) * 4 + 3;
            if (texture.rgba[alpha] == 0) {
                continue;
            }
            min_x = std::min(min_x, x);
            min_y = std::min(min_y, y);
            max_x = std::max(max_x, x);
            max_y = std::max(max_y, y);
            found = true;
        }
    }

    if (!found) {
        texture.visible_width = texture.width;
        texture.visible_height = texture.height;
        return;
    }
    texture.visible_x = min_x;
    texture.visible_y = min_y;
    texture.visible_width = max_x - min_x + 1;
    texture.visible_height = max_y - min_y + 1;
}

} // namespace

bool build_item_icon_images(std::span<const uint8_t> layer_counts,
    std::span<const ObjectItemIconLayer> layers, ItemIconTextureCache& cache,
    ItemIconBatch& output, std::string& error)
{
    error.clear();
    if (layer_counts.size() > UINT32_MAX) {
        error = "Item icon batch exceeds the result count range";
        return false;
    }
    size_t offset = 0;
    for (size_t item = 0; item < layer_counts.size(); ++item) {
        const uint8_t count = layer_counts[item];
        if (count > ObjectItemIconState::max_layers_per_variant || count > layers.size() - offset) {
            error = absl::StrCat("Item icon ", item, " has ", uint32_t(count),
                " layers; maximum ", uint32_t(ObjectItemIconState::max_layers_per_variant),
                ", available ", layers.size() - offset);
            return false;
        }
        for (size_t position = offset; position < offset + count; ++position) {
            const auto& layer = layers[position];
            if ((layer.flags & ~(ObjectItemIconFlags::plt | ObjectItemIconFlags::allow_default)) != 0
                || (layer.resource.empty()
                    && ((layer.flags & ObjectItemIconFlags::allow_default) == 0 || layer.fallback.empty()))) {
                error = absl::StrCat("Item icon ", item, " layer ", position - offset,
                    " has invalid flags or resource '", layer.resource.view(), "'");
                return false;
            }
        }
        offset += count;
    }
    if (offset != layers.size()) {
        error = absl::StrCat("Item icon batch declares ", offset,
            " layers but contains ", layers.size());
        return false;
    }

    ItemIconBatch next;
    next.sources.resize(layer_counts.size());
    absl::flat_hash_set<std::string_view> retained_sources;
    retained_sources.reserve(cache.retained_sources.size() + next.sources.size());
    for (const auto& source : cache.retained_sources) {
        if (!source.empty()) { retained_sources.insert(source); }
    }
    const uint64_t generation = kernel::resman().generation();
    if (cache.resource_generation != generation) {
        cache.resource_generation = generation;
        std::erase_if(cache.textures, [&retained_sources](const auto& texture) {
            return !retained_sources.contains(texture.source);
        });
    }

    offset = 0;
    for (size_t index = 0; index < layer_counts.size(); ++index) {
        const auto item_layers = layers.subspan(offset, layer_counts[index]);
        offset += layer_counts[index];
        if (item_layers.empty()) {
            next.protocol_valid = false;
            if (next.diagnostic.empty()) {
                next.diagnostic = "Item has no materialized Smalls icon rows";
            }
            ++next.missing_count;
            continue;
        }

        std::string source = icon_source(item_layers);
        const auto existing = std::lower_bound(cache.textures.begin(), cache.textures.end(), source,
            [](const RmlGeneratedTexture& texture, std::string_view key) {
                return texture.source < key;
            });
        if (existing != cache.textures.end() && existing->source == source) {
            next.sources[index] = std::move(source);
            continue;
        }

        RmlGeneratedTexture texture;
        if (!build_icon(item_layers, texture)) {
            ++next.missing_count;
            continue;
        }
        measure_visible_bounds(texture);
        texture.source = source;
        cache.textures.insert(existing, std::move(texture));
        next.sources[index] = std::move(source);
    }

    for (const auto& source : next.sources) {
        if (!source.empty()) {
            retained_sources.insert(source);
        }
    }
    const auto removed = std::remove_if(cache.textures.begin(), cache.textures.end(),
        [&retained_sources](const RmlGeneratedTexture& texture) {
            return !retained_sources.contains(texture.source);
        });
    cache.textures.erase(removed, cache.textures.end());
    output = std::move(next);
    return true;
}

bool build_item_icon_images(const server::WorkspaceItemIcons& icons,
    ItemIconTextureCache& cache, ItemIconBatch& output, std::string& error)
{
    error.clear();
    if (!icons.world || icons.variant >= ObjectItemIconState::variant_count
        || icons.items.empty() || icons.items.size() > object_list_page_limit
        || icons.layers.size() > icons.items.size() * ObjectItemIconState::max_layers_per_variant) {
        error = "Invalid selected Item icon batch size, world or variant";
        return false;
    }
    std::vector<uint8_t> counts;
    std::vector<ObjectItemIconLayer> layers;
    counts.reserve(icons.items.size());
    layers.reserve(icons.layers.size());
    size_t cursor = 0;
    for (size_t i = 0; i < icons.items.size(); ++i) {
        const auto& item = icons.items[i];
        if (item.item.id == object_invalid || item.item.version == ObjectHandle::max_version
            || item.item.type != ObjectType::item || item.layers.first != cursor
            || item.layers.count > ObjectItemIconState::max_layers_per_variant
            || item.layers.count > icons.layers.size() - cursor) {
            error = absl::StrCat("Invalid selected Item icon range at index ", i);
            return false;
        }
        counts.push_back(static_cast<uint8_t>(item.layers.count));
        for (size_t position = cursor; position < cursor + item.layers.count; ++position) {
            const auto& source = icons.layers[position];
            if (source.resource.size() > Resref::maximum_size || source.fallback.size() > Resref::maximum_size
                || source.resource.find('\0') != std::string::npos || source.fallback.find('\0') != std::string::npos) {
                error = absl::StrCat("Invalid selected Item icon resource at item ", i,
                    " layer ", position - cursor);
                return false;
            }
            layers.push_back({Resref{source.resource.c_str()}, Resref{source.fallback.c_str()},
                source.plt_colors, source.part, source.flags});
        }
        cursor += item.layers.count;
    }
    if (cursor != icons.layers.size()) {
        error = "Selected Item icon batch contains unreferenced layers";
        return false;
    }
    return build_item_icon_images(counts, layers, cache, output, error);
}

void build_item_icon_images(uint8_t variant,
    std::span<const ObjectHandle> items,
    ItemIconTextureCache& cache,
    ItemIconBatch& output)
{
    if (items.size() > UINT32_MAX) {
        output = {};
        output.protocol_valid = false;
        output.diagnostic = "Item icon batch exceeds the result count range";
        output.missing_count = UINT32_MAX;
        return;
    }
    if (variant >= ObjectItemIconState::variant_count) {
        output = {};
        output.sources.resize(items.size());
        output.protocol_valid = false;
        output.diagnostic = "Item icon variant is outside the materialized range";
        output.missing_count = static_cast<uint32_t>(items.size());
        return;
    }
    std::vector<uint8_t> counts;
    std::vector<ObjectItemIconLayer> layers;
    counts.reserve(items.size());
    for (const auto item : items) {
        const auto* state = item.type == ObjectType::item
            ? kernel::objects().components().find_item_icons(item)
            : nullptr;
        const auto item_layers = state ? state->variant(variant) : std::span<const ObjectItemIconLayer>{};
        counts.push_back(static_cast<uint8_t>(item_layers.size()));
        layers.insert(layers.end(), item_layers.begin(), item_layers.end());
    }
    std::string error;
    if (!build_item_icon_images(counts, layers, cache, output, error)) {
        output = {};
        output.sources.resize(items.size());
        output.protocol_valid = false;
        output.diagnostic = std::move(error);
        output.missing_count = static_cast<uint32_t>(items.size());
    }
}

} // namespace nw::toolset

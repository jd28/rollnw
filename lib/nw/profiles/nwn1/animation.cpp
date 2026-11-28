#include "animation.hpp"

#include "../../kernel/ModelCache.hpp"
#include "../../objects/ObjectManager.hpp"
#include "../../resources/ResourceManager.hpp"
#include "../../smalls/runtime.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace nwn1 {

bool resolve_creature_action_animation_timings(std::span<const nw::ObjectHandle> actors,
    std::span<CreatureActionAnimationTimings> timings)
{
    std::fill(timings.begin(), timings.end(), CreatureActionAnimationTimings{});
    if (actors.size() != timings.size()) { return false; }
    std::vector<nw::CreatureModelSelection> selections;
    std::vector<size_t> indices;
    for (size_t index = 0; index < actors.size(); ++index) {
        const auto actor = actors[index];
        const auto* visual = actor.type == nw::ObjectType::creature && nw::kernel::objects().valid(actor)
            ? nw::kernel::objects().components().find_visual(actor)
            : nullptr;
        if (!visual) { continue; }
        selections.push_back({visual->appearance, visual->body_variant});
        indices.push_back(index);
    }
    std::vector<nw::CreatureModelDisplay> displays(selections.size());
    for (size_t begin = 0; begin < selections.size(); begin += 4096) {
        const size_t count = std::min(size_t{4096}, selections.size() - begin);
        nw::String error;
        if (!nw::kernel::runtime().profile_creature_models(std::span{selections}.subspan(begin, count),
                std::span{displays}.subspan(begin, count), error)) {
            // Failed rows retain the existing immediate-action fallback.
            LOG_F(WARNING, "Creature action model projection failed: {}", error);
        }
    }
    for (size_t row = 0; row < displays.size(); ++row) {
        if (!displays[row].valid()) { continue; }
        const size_t index = indices[row];
        std::optional<std::string> resource;
        for (const auto& candidate : displays[row].models) {
            if (nw::kernel::resman().contains({nw::Resref{candidate}, nw::ResourceType::mdl})) {
                resource = candidate;
                break;
            }
        }
        if (!resource) { continue; }
        auto* mdl = nw::kernel::models().load(*resource);
        if (!mdl) { continue; }
        constexpr std::array names{"getlow", "drwright", "drwleft"};
        for (size_t animation = 0; animation < names.size(); ++animation) {
            for (auto* source = mdl; source; source = source->model.supermodel.get()) {
                const auto* clip = source->model.find_animation(names[animation]);
                if (!clip) { continue; }
                if (!std::isfinite(clip->length) || clip->length <= 0.0f) { break; }
                if (animation == 0) {
                    timings[index].pickup_duration = clip->length;
                } else {
                    auto& hand = timings[index].hands[animation - 1];
                    hand.duration = clip->length;
                    for (const auto& event : clip->events) {
                        if (event.name == "draw_weapon" && std::isfinite(event.time)
                            && event.time >= 0.0f && event.time <= clip->length
                            && (hand.draw_marker < 0.0f || event.time < hand.draw_marker)) {
                            hand.draw_marker = event.time;
                        }
                    }
                }
                break;
            }
        }
        nw::kernel::models().release(*resource);
    }
    return true;
}

} // namespace nwn1

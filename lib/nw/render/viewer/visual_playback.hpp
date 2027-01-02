#pragma once

#include "preview_scene.hpp"

#include <algorithm>
#include <cmath>

namespace nw::render::viewer {

void update_cast_particles(const PreviewScene& scene, std::span<SceneParticleSystem> particles, std::vector<LocalLight>& lights);

// Indices can change when a creature replaces equipment. Resolve against
// the current scene and retain the last known point if the target leaves.
inline bool visual_anchor_transform(const PreviewScene& scene, ObjectHandle owner,
    std::string_view socket, glm::mat4& root)
{
    if (scene.runtime_update_indices_dirty) { return false; }
    const auto& rows = scene.area_object_model_indices;
    auto row = std::ranges::lower_bound(rows, owner, std::less<>{}, &AreaObjectModelIndexEntry::object);
    for (; row != rows.end() && row->object == owner; ++row) {
        const auto* instance = scene.static_model_instance(row->model_index);
        const auto& model = scene.static_models[row->model_index];
        if (!model || !instance) { continue; }
        if (socket.empty()) {
            root = instance->root_transform;
            return std::isfinite(root[3].x) && std::isfinite(root[3].y) && std::isfinite(root[3].z);
        }
        const auto* anchor = model->socket(model->socket_index(socket));
        glm::mat4 transform{1.0f};
        if (anchor && anchor->source_node_index <= INT32_MAX
            && model_instance_node_world_transform(*instance, int32_t(anchor->source_node_index), transform)) {
            // The hand supplies position. Orient the effect with the actor,
            // so wrist rotation doesn't spin the ring during release.
            root = instance->root_transform;
            root[3] = transform[3];
            return std::isfinite(root[3].x) && std::isfinite(root[3].y) && std::isfinite(root[3].z);
        }
    }
    return false;
}

inline glm::vec3 visual_anchor(const PreviewScene& scene, ObjectHandle owner,
    std::string_view socket, glm::vec3 fallback)
{
    glm::mat4 root{1.0f};
    return visual_anchor_transform(scene, owner, socket, root) ? glm::vec3{root[3]} : fallback;
}

// A distance emitter can travel around a stationary target through animated
// parents. Before compilation, size the distance emitters for one pass
// and return positions in [sample][emitter] order, or {} for static art.
std::vector<glm::vec3> prepare_emitter_paths(const model::Mdl& mdl, const model::Animation& animation,
    std::span<ParticleEmitterDef> emitters);

// MDL emitter and reference positions share the effect model's local space.
// Move both or gravity pulls the particles back toward the world's origin.
inline void position_visual_emitters(ParticleSystemInstance& system, std::span<const glm::vec3> samples,
    const glm::mat4& root, float progress, bool initial)
{
    const auto count = system.emitters.size();
    if (!count) { return; }
    const auto frames = samples.size() / count;
    const float frame = frames > 1 && std::isfinite(progress) ? std::clamp(progress, 0.f, 1.f) * float(frames - 1) : 0.f;
    const auto first = size_t(frame);
    const auto next = first + 1 < frames ? first + 1 : first;
    for (size_t i = 0; i < count; ++i) {
        auto& emitter = system.emitters[i];
        const auto& attachment = system.effect->emitters[i].attachment;
        emitter.world_transform = root * attachment.default_transform;
        if (frames > 1) {
            const auto offset = glm::mix(samples[first * count + i], samples[next * count + i], frame - float(first));
            emitter.world_transform[3] = root * glm::vec4{offset, 1.f};
        }
        if (attachment.has_default_target_offset) {
            emitter.target_point = glm::vec3{root * glm::vec4{attachment.default_target_offset, 1.0f}};
        }
        if (initial) { emitter.prev_world_pos = glm::vec3{emitter.world_transform[3]}; }
    }
}

} // namespace nw::render::viewer

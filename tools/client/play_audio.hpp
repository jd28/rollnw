#pragma once

#include "play_sounds.hpp"

#include <SDL3/SDL_audio.h>

#include <array>
#include <memory>

namespace nw::toolset {

// One pool per client frame loop. Each SDL stream plays one independent
// sound at a time. Destroy streams before the client shuts down SDL.
struct PlayAudio {
    using Stream = std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)>;
    struct Voice {
        Stream stream{nullptr, SDL_DestroyAudioStream};
        ObjectHandle caster{};
    };
    std::array<Voice, 12> voices;
    Stream potion{nullptr, SDL_DestroyAudioStream};
};

void play_sounds(PlayAudio& audio, PlaySounds& pending);
void play_potion_feedback(PlayAudio& audio, int32_t& pending_heal);

} // namespace nw::toolset

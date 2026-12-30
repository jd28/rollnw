#include "play_audio.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/log.hpp>
#include <nw/resources/ResourceManager.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <utility>

namespace nw::toolset {
namespace {

bool queue_wav(PlayAudio::Stream& stream, const PlaySound& cue, float gain)
{
    if (!std::isfinite(cue.offset_seconds) || cue.offset_seconds < 0.0f
        || !std::isfinite(cue.duration_seconds) || cue.duration_seconds < 0.0f) { return false; }
    const auto sound = kernel::resman().demand({cue.resource, ResourceType::wav});
    if (sound.bytes.size() == 0 || sound.bytes.size() > 4 * 1024 * 1024) { return false; }
    if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOG_F(WARNING, "Game audio unavailable: {}", SDL_GetError());
        return false;
    }
    SDL_AudioSpec spec{};
    uint8_t* pcm = nullptr;
    uint32_t size = 0;
    if (!SDL_LoadWAV_IO(SDL_IOFromConstMem(sound.bytes.data(), sound.bytes.size()), true, &spec, &pcm, &size)) {
        LOG_F(WARNING, "Cannot decode {}: {}", cue.resource.view(), SDL_GetError());
        return false;
    }
    const std::unique_ptr<uint8_t, decltype(&SDL_free)> samples{pcm, SDL_free};
    const auto stride = SDL_AUDIO_FRAMESIZE(spec);
    if (!stride || spec.freq <= 0 || size > INT_MAX) { return false; }
    const auto frames = size / stride;
    const auto samples_at = [&](float seconds) {
        return static_cast<uint32_t>(std::min<double>(frames, double(seconds) * spec.freq));
    };
    const auto first = samples_at(cue.offset_seconds);
    const auto count = cue.duration_seconds > 0.f
        ? std::min(frames - first, samples_at(cue.duration_seconds))
        : frames - first;
    if (!count) { return false; }
    if (!stream) { stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr)); }
    if (!stream || !SDL_SetAudioStreamFormat(stream.get(), &spec, nullptr)
        || !SDL_SetAudioStreamGain(stream.get(), gain)
        || !SDL_PutAudioStreamData(stream.get(), samples.get() + first * stride, static_cast<int>(count * stride))) {
        LOG_F(WARNING, "Cannot queue {}: {}", cue.resource.view(), SDL_GetError());
        return false;
    }
    return true;
}

void start(PlayAudio::Stream& stream)
{
    if (stream && (!SDL_FlushAudioStream(stream.get()) || !SDL_ResumeAudioStreamDevice(stream.get()))) {
        LOG_F(WARNING, "Cannot start game audio: {}", SDL_GetError());
        stream.reset();
    }
}

} // namespace

void play_sounds(PlayAudio& audio, PlaySounds& pending)
{
    for (const auto& cue : pending) {
        if (cue.resource.empty()) {
            if (cue.caster == ObjectHandle{}) { continue; }
            for (auto& voice : audio.voices) {
                if (voice.stream && voice.caster == cue.caster) {
                    SDL_ClearAudioStream(voice.stream.get());
                    voice.caster = ObjectHandle{};
                }
            }
            continue;
        }
        auto slot = std::ranges::find_if(audio.voices, [](const auto& voice) {
            return !voice.stream || SDL_GetAudioStreamQueued(voice.stream.get()) == 0;
        });
        // Leave existing sounds intact if the scene exceeds the voice budget.
        if (slot == audio.voices.end() || !queue_wav(slot->stream, cue, 0.3f)) { continue; }
        slot->caster = cue.caster;
        start(slot->stream);
    }
    pending.clear();
}

void play_potion_feedback(PlayAudio& audio, int32_t& pending_heal)
{
    if (pending_heal <= 0) { return; }
    const auto healed = std::exchange(pending_heal, 0);
    LOG_F(INFO, "[inventory] Drank a healing potion and recovered {} HP.", healed);
    if (audio.potion) { SDL_ClearAudioStream(audio.potion.get()); }
    for (const auto* cue : {"gui_potiondrink", "sim_heal01"}) {
        queue_wav(audio.potion, PlaySound{.resource = Resref{cue}}, 1.0f);
    }
    start(audio.potion);
}

} // namespace nw::toolset

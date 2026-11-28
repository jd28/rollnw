#pragma once

#include <nw/gfx/gfx.hpp>

#include <filesystem>
#include <vector>

namespace {
struct TestGfxRuntime {
    nw::gfx::Core* core = nullptr;
    nw::gfx::Context* context = nullptr;
    bool owns_sdl_video = false;

    ~TestGfxRuntime()
    {
        if (context) {
            nw::gfx::wait_idle(context);
            nw::gfx::destroy_context(context);
        }
        if (core) {
            nw::gfx::destroy_core(core);
        }
        if (owns_sdl_video) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
        }
    }

    bool initialize()
    {
        if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0u) {
            SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
            if (!SDL_Init(SDL_INIT_VIDEO)) {
                return false;
            }
            owns_sdl_video = true;
        }

        nw::gfx::CoreConfig core_config{};
        core_config.app_name = "rollnw_test";
        core_config.enable_validation = false;
        core = nw::gfx::create_core(core_config);
        if (!core) {
            return false;
        }

        nw::gfx::ContextDesc context_desc{};
        context_desc.width = 256;
        context_desc.height = 256;
        context = nw::gfx::create_context(core, context_desc);
        return context != nullptr;
    }
};

inline std::vector<std::filesystem::path> viewer_shader_roots()
{
    std::vector<std::filesystem::path> roots;
    const std::filesystem::path candidates[] = {
        "lib/nw/render/shaders",
        "build/tools/mudl/shaders",
        "../../lib/nw/render/shaders",
        "../tools/mudl/shaders",
    };
    for (const auto& candidate : candidates) {
        if (std::filesystem::is_directory(candidate)) {
            roots.push_back(candidate);
        }
    }
    return roots;
}

} // namespace

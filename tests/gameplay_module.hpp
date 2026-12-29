#pragma once

#include "project.hpp"

#include <nw/objects/Area.hpp>
#include <nw/objects/Module.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>

namespace nw::toolset {

// Shared by the in-process replay and the separate local server test.
void write_missing_patrol(const std::filesystem::path& project, bool dm);

} // namespace nw::toolset

namespace nw::test {

// Leave the single-area project in the test output directory so a failed
// gameplay sequence can be replayed in the client with --play <path>.
inline void write_gameplay_module(const std::filesystem::path& path, const Area& area, glm::vec3 entry)
{
    namespace fs = std::filesystem;
    const auto project = toolset::initialize_project(path, "Gameplay test");
    ASSERT_TRUE(project.ok) << project.message;

    Module module;
    module.name.add(LanguageID::english, "Gameplay test");
    module.areas = Vector<Resref>{area.resref};
    module.entry_area = area.resref;
    module.entry_position = entry;
    module.entry_orientation = {0.0f, 1.0f, 0.0f};
    module.dawn_hour = 6;
    module.dusk_hour = 18;
    module.start_hour = 13;
    module.minutes_per_hour = 2;
    module.start_day = 1;
    module.start_month = 1;
    module.start_year = 1372;

    const auto shared = path / "shared";
    fs::create_directories(shared / "areas");
    fs::create_directories(shared / "factions");
    fs::copy_file("test_data/user/scratch/repute.fac.json", shared / "factions/repute.fac.json",
        fs::copy_options::overwrite_existing);
    nlohmann::json ifo, caf;
    ASSERT_TRUE(Module::serialize(&module, ifo));
    serialize(&area, caf);
    ASSERT_TRUE(std::ofstream(shared / "module.ifo.json") << ifo << std::flush);
    ASSERT_TRUE(std::ofstream(shared / "areas" / (std::string(area.resref.view()) + ".caf.json")) << caf << std::flush);
}

} // namespace nw::test

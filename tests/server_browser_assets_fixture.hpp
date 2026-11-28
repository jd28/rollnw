#pragma once

#include "../tools/client/browser_assets.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/model/Mdl.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/server/browser_catalog.hpp>

#include <gtest/gtest.h>

#include <fstream>

namespace {
using namespace nw;
using namespace nw::server;
using namespace nw::toolset;
namespace fs = std::filesystem;
using namespace std::literals;

class BrowserAssetAcquisition : public ::testing::Test {
protected:
    fs::path root;
    BrowserSession session;
    BrowserCatalog catalog;
    std::unique_ptr<ResourceManager> resources;
    std::string error;

    void write(const fs::path& path, std::string_view text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream file{path, std::ios::binary};
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        ASSERT_TRUE(file);
    }
    static std::string model(std::string_view name)
    {
        return "newmodel " + std::string{name} + "\nsetsupermodel " + std::string{name}
        + " NULL\nbeginmodelgeom " + std::string{name}
        + "\nnode dummy root\nparent NULL\nendnode\nendmodelgeom " + std::string{name}
        + "\ndonemodel " + std::string{name} + "\n";
    }
    uint32_t add(std::string path, std::string_view bytes, bool startup = false)
    {
        const uint32_t id = static_cast<uint32_t>(catalog.resources.size() + 1);
        const auto source = root / "source" / path;
        write(source, bytes);
        const auto key = Resource::from_path(path);
        catalog.resources.push_back({id, static_cast<uint32_t>(bytes.size()), static_cast<uint32_t>(key.type), path, path,
            path.ends_with(".json") ? "json" : "binary", startup});
        catalog.sources.push_back({source, fs::last_write_time(source), nullptr, {}});
        return id;
    }
    void SetUp() override
    {
        root = fs::temp_directory_path() / "rollnw-browser-assets" / ::testing::UnitTest::GetInstance()->current_test_info()->name();
        fs::remove_all(root);
        catalog.world = 7;
        ASSERT_TRUE(start_browser_session(session, root / "cache", error)) << error;
        session.dependencies.world = catalog.world;
        session.phase = BrowserPhase::dependencies;
        add("module.ifo.json", "{}", true);
    }
    void TearDown() override
    {
        resources.reset(); // Release every cache/container consumer first.
        close_browser_session(session);
        fs::remove_all(root);
    }
    void exchange()
    {
        auto request = next_browser_request(session);
        ASSERT_TRUE(request.has_value());
        std::array<BrowserMessage, 1> reply;
        ASSERT_TRUE(serve_browser_requests(catalog, std::span{&*request, 1}, reply, error)) << error;
        std::array<std::string, 1> encoded;
        ASSERT_TRUE(encode_browser_messages(reply, encoded));
        const std::array<std::string_view, 1> bytes{encoded[0]};
        ASSERT_TRUE(decode_browser_messages(bytes, reply));
        ASSERT_TRUE(accept_browser_messages(session, reply)) << session.diagnostic;
    }
    void mount()
    {
        const BrowserMessage ready{.kind = BrowserMessageKind::ready, .world = catalog.world, .generation = 1, .total = static_cast<uint32_t>(catalog.resources.size())};
        ASSERT_TRUE(accept_browser_messages(session, std::span{&ready, 1}));
        while (session.phase != BrowserPhase::finalize) {
            exchange();
            if (HasFatalFailure()) { return; }
        }
        resources = std::make_unique<ResourceManager>(kernel::global_allocator());
        if (fs::exists(root / "override")) {
            ASSERT_TRUE(resources->add_override_container(root, "override"));
        }
        if (fs::exists(root / "base")) {
            ASSERT_TRUE(resources->add_base_container(root, "base"));
        }
        ASSERT_TRUE(resources->load_module(session.resources_path));
        if (fs::exists(root / "hak")) {
            ASSERT_EQ(resources->load_module_haks({"test_hak"}, {root / "hak"}), 1u);
        }
        resources->build_registry();
        session.phase = BrowserPhase::ready;
        session.published = session.complete;
    }
    void download(const BrowserAssets& assets)
    {
        while (!browser_assets_downloaded(session, assets, error)) {
            ASSERT_TRUE(error.empty()) << error;
            exchange();
            if (HasFatalFailure()) { return; }
        }
    }
};

} // namespace

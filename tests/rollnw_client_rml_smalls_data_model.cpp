#include "creature_sheet_presentation.hpp"
#include "rml_smalls_bridge.hpp"
#include "rml_smalls_data_model.hpp"
#include "rml_smalls_language_binding.hpp"
#include "script_commands.hpp"
#include "smalls_view.hpp"
#include "toolset_backend.hpp"

#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <RmlUi/Core.h>

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <string>

namespace {

class NullRenderInterface final : public Rml::RenderInterface {
public:
    Rml::CompiledGeometryHandle CompileGeometry(
        Rml::Span<const Rml::Vertex>, Rml::Span<const int>) override
    {
        return 1;
    }

    void RenderGeometry(
        Rml::CompiledGeometryHandle, Rml::Vector2f, Rml::TextureHandle) override
    {
    }
    void ReleaseGeometry(Rml::CompiledGeometryHandle) override { }

    Rml::TextureHandle LoadTexture(
        Rml::Vector2i&, const Rml::String&) override
    {
        return 0;
    }
    Rml::TextureHandle GenerateTexture(
        Rml::Span<const Rml::byte>, Rml::Vector2i) override
    {
        return 0;
    }
    void ReleaseTexture(Rml::TextureHandle) override { }

    void EnableScissorRegion(bool) override { }
    void SetScissorRegion(Rml::Rectanglei) override { }
};

class RmlScope {
public:
    explicit RmlScope(Rml::RenderInterface& renderer)
    {
        Rml::SetRenderInterface(&renderer);
        initialized_ = Rml::Initialise();
    }

    ~RmlScope()
    {
        if (initialized_) {
            Rml::Shutdown();
        }
        Rml::SetRenderInterface(nullptr);
    }

    [[nodiscard]] bool initialized() const noexcept { return initialized_; }

private:
    bool initialized_ = false;
};

class DestroyedViewWarningCapture final : public Rml::SystemInterface {
public:
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
    {
        if (message == "Could not retrieve element in view, was it destroyed?") {
            ++count;
        }
        return Rml::SystemInterface::LogMessage(type, message);
    }

    size_t count = 0;
};

class SystemInterfaceScope {
public:
    explicit SystemInterfaceScope(Rml::SystemInterface& system)
        : previous_{Rml::GetSystemInterface()}
    {
        Rml::SetSystemInterface(&system);
    }

    ~SystemInterfaceScope() { Rml::SetSystemInterface(previous_); }

private:
    Rml::SystemInterface* previous_ = nullptr;
};

class KernelServiceScope {
public:
    KernelServiceScope() { nw::kernel::services().start(); }
    ~KernelServiceScope()
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
    }
};

class DisabledInitKernelServiceScope {
public:
    DisabledInitKernelServiceScope()
        : previous_init_module_{nw::kernel::config().init_module()}
    {
        auto& services = nw::kernel::services();
        services.shutdown();
        nw::kernel::config().set_init_module("");
        services.start();
    }

    ~DisabledInitKernelServiceScope()
    {
        auto& services = nw::kernel::services();
        services.shutdown();
        nw::kernel::config().set_init_module(previous_init_module_);
        services.start();
    }

private:
    std::string previous_init_module_;
};

class CurrentPathScope {
public:
    explicit CurrentPathScope(const std::filesystem::path& path)
        : previous_{std::filesystem::current_path()}
    {
        std::filesystem::current_path(path);
    }

    ~CurrentPathScope() { std::filesystem::current_path(previous_); }

private:
    std::filesystem::path previous_;
};

} // namespace

TEST(ClientRmlSmallsDataModel, ReadsAndRefreshesModuleGlobalStructArrays)
{
    KernelServiceScope kernel;
    auto& runtime = nw::kernel::runtime();
    auto* script = runtime.load_module_from_source("test.rml_smalls_data_model", R"(
        type Row {
            label: string;
            value: int;
            enabled: bool;
        };

        type Model {
            title: string;
            rows: array!(Row);
        };

        var rml_model: Model = {
            title = "Initial",
            rows = {
                Row { label = "Alpha", value = 7, enabled = true },
                Row { label = "Beta", value = 11, enabled = false },
            },
        };

        fn replace_model() {
            rml_model = {
                title = "Changed",
                rows = {
                    Row { label = "Gamma", value = 13, enabled = true },
                },
            };
        }
    )");
    ASSERT_NE(script, nullptr);
    ASSERT_NE(runtime.get_or_compile_module(script), nullptr);

    NullRenderInterface renderer;
    RmlScope rml{renderer};
    ASSERT_TRUE(rml.initialized());
    auto* context = Rml::CreateContext(
        "rml-smalls-data-model-test", Rml::Vector2i{640, 480});
    ASSERT_NE(context, nullptr);

    nw::toolset::RmlSmallsDataModel missing_model;
    const std::array missing_bindings{
        nw::toolset::RmlSmallsGlobalBinding{
            .variable = "missing",
            .module = "test.rml_smalls_data_model",
            .global = "not_a_global",
        },
    };
    EXPECT_FALSE(missing_model.initialize(
        *context, runtime, "missing_smalls_test", missing_bindings));

    nw::toolset::RmlSmallsDataModel model;
    const std::array bindings{
        nw::toolset::RmlSmallsGlobalBinding{
            .variable = "editor",
            .module = "test.rml_smalls_data_model",
            .global = "rml_model",
        },
    };
    ASSERT_TRUE(model.initialize(
        *context, runtime, "smalls_test", bindings));

    auto* document = context->LoadDocumentFromMemory(R"(
        <rml>
        <body data-model="smalls_test">
            <div id="title">{{ editor.title }}</div>
            <div id="rows">
                <span data-for="row : editor.rows">{{ row.label }}={{ row.value }};</span>
            </div>
            <div id="missing">{{ editor.rows[99].label }}</div>
        </body>
        </rml>
    )");
    ASSERT_NE(document, nullptr);
    document->Show();
    context->Update();

    EXPECT_EQ(document->GetElementById("title")->GetInnerRML(), "Initial");
    const Rml::String initial_rows = document->GetElementById("rows")->GetInnerRML();
    EXPECT_NE(initial_rows.find("<span>Alpha=7;</span>"), Rml::String::npos);
    EXPECT_NE(initial_rows.find("<span>Beta=11;</span>"), Rml::String::npos);
    EXPECT_TRUE(document->GetElementById("missing")->GetInnerRML().empty());

    const auto result = runtime.execute_script(
        "test.rml_smalls_data_model", "replace_model", {});
    ASSERT_TRUE(result.ok());
    model.dirty_all();
    context->Update();

    EXPECT_EQ(document->GetElementById("title")->GetInnerRML(), "Changed");
    const Rml::String changed_rows = document->GetElementById("rows")->GetInnerRML();
    EXPECT_NE(changed_rows.find("<span>Gamma=13;</span>"), Rml::String::npos);
    EXPECT_EQ(changed_rows.find("<span>Beta=11;</span>"), Rml::String::npos);

    document->Close();
    model.shutdown();
    EXPECT_TRUE(Rml::RemoveContext("rml-smalls-data-model-test"));
}

TEST(ClientRmlSmallsDataModel,
    RendersCreatureSheetFromToolsetPresentationBatchWithoutStartupInit)
{
    DisabledInitKernelServiceScope kernel;
    ASSERT_TRUE(nw::kernel::config().init_module().empty());
    CurrentPathScope source_root{ROLLNW_TEST_SOURCE_DIR};
    auto& runtime = nw::kernel::runtime();
    runtime.add_module_path("build/tests/stdlib/core");
    runtime.add_module_path("build/tests/stdlib/nwn1");
    runtime.add_module_path("build/tests/stdlib/toolset");
    ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);

    auto* creature = nw::kernel::objects().load_file<nw::Creature>(
        "build/tests/test_data/user/development/pl_agent_001.utc");
    ASSERT_NE(creature, nullptr);
    runtime.init_object_propsets(creature->handle());
    auto object = nw::smalls::Value::make_object(creature->handle());
    object.type_id = runtime.object_subtype_for_tag(creature->handle().type);

    NullRenderInterface renderer;
    DestroyedViewWarningCapture warning_capture;
    SystemInterfaceScope system_interface{warning_capture};
    RmlScope rml{renderer};
    ASSERT_TRUE(rml.initialized());
    ASSERT_TRUE(Rml::LoadFontFace(
        "tools/client/assets/fonts/inter/Inter-Regular.ttf"));
    auto* context = Rml::CreateContext(
        "creature-sheet-data-model-test", Rml::Vector2i{800, 600});
    ASSERT_NE(context, nullptr);

    nw::toolset::RmlSmallsDataModel model;
    const std::array bindings{
        nw::toolset::RmlSmallsGlobalBinding{
            .variable = "toolset",
            .module = "toolset.ui",
            .global = "rml_model",
        },
    };
    ASSERT_TRUE(model.initialize(
        *context, runtime, "toolset_presentation", bindings));

    const std::string source = R"RML(
        <rml>
        <head>
          <link type="text/template" href="tools/client/ui/creature_editor.rml" />
          <style>body, button, input { font-family: Inter; font-weight: normal; }</style>
        </head>
        <body data-model="toolset_presentation">
          <div id="workspace_content"></div>
        </body>
        </rml>
    )RML";
    auto* document = context->LoadDocumentFromMemory(
        source, "creature_sheet_data_model_test.rml");
    ASSERT_NE(document, nullptr);
    document->Show();
    context->Update();

    auto* workspace = document->GetElementById("workspace_content");
    ASSERT_NE(workspace, nullptr);
    workspace->SetInnerRML(
        "<template src=\"creature-workbench\"></template>");
    workspace->SetInnerRML(
        "<template src=\"creature-workbench\"></template>");
    auto* rows = document->GetElementById("creature_sheet_rows");
    ASSERT_NE(rows, nullptr);

    const auto refreshed = runtime.execute_script(
        "toolset.ui", "refresh_creature_sheet_model", {object});
    ASSERT_TRUE(refreshed.ok()) << refreshed.error_message;
    model.dirty_all();
    context->Update();

    EXPECT_NE(document->GetElementById("creature_tab_details"), nullptr);
    EXPECT_NE(document->GetElementById("creature_tab_sheet"), nullptr);
    EXPECT_NE(document->GetElementById("creature_tab_inventory"), nullptr);
    const Rml::String markup = rows->GetInnerRML();
    EXPECT_NE(markup.find("Summary"), Rml::String::npos);
    EXPECT_NE(markup.find("Agent"), Rml::String::npos);
    EXPECT_NE(markup.find("Armor Class"), Rml::String::npos);
    EXPECT_NE(markup.find("Strength"), Rml::String::npos);
    EXPECT_NE(markup.find("Saving Throws"), Rml::String::npos);

    Rml::ElementList labels;
    rows->GetElementsByClassName(labels, "property_tree_label");
    ASSERT_FALSE(labels.empty());
    Rml::ElementList values;
    rows->GetElementsByClassName(values, "property_tree_value");
    Rml::ElementList twisties;
    rows->GetElementsByClassName(twisties, "tree_twisty");
    EXPECT_EQ(labels.size(), values.size());
    EXPECT_EQ(labels.size(), twisties.size());
    for (const auto* label : labels) {
        ASSERT_NE(label, nullptr);
        EXPECT_FALSE(label->GetInnerRML().empty());
    }

    workspace->SetInnerRML(
        "<template src=\"creature-workbench\"></template>");
    rows = document->GetElementById("creature_sheet_rows");
    ASSERT_NE(rows, nullptr);
    model.dirty_all();
    context->Update();
    EXPECT_NE(rows->GetInnerRML().find("Summary"), Rml::String::npos);
    EXPECT_EQ(warning_capture.count, 0);

    auto invalid = nw::smalls::Value::make_object(nw::ObjectHandle{});
    const auto cleared = runtime.execute_script(
        "toolset.ui", "refresh_creature_sheet_model", {invalid});
    ASSERT_TRUE(cleared.ok()) << cleared.error_message;
    model.dirty_all();
    context->Update();

    const Rml::String cleared_markup = rows->GetInnerRML();
    EXPECT_NE(cleared_markup.find("Waiting for a live Creature"),
        Rml::String::npos);
    EXPECT_EQ(cleared_markup.find("Summary"), Rml::String::npos);

    const auto restored = runtime.execute_script(
        "toolset.ui", "refresh_creature_sheet_model", {object});
    ASSERT_TRUE(restored.ok()) << restored.error_message;
    model.dirty_all();
    context->Update();
    EXPECT_NE(rows->GetInnerRML().find("Summary"), Rml::String::npos);

    // The profile's real sheet survives the wire and publishes into the same
    // template without creating a native counterpart for the server owner.
    const auto native_markup = rows->GetInnerRML();
    const auto object_count = nw::kernel::objects().object_count();
    const nw::ObjectHandle remote{nw::ObjectID{500}, nw::ObjectType::creature, 17};
    ASSERT_FALSE(nw::kernel::objects().valid(remote));
    std::string error;
    {
        const nw::ObjectInspectionSelection selected{creature->handle(), nw::ObjectInspectionSurface::creature_sheet};
        nw::ObjectInspection captured;
        ASSERT_TRUE(runtime.profile_object_inspections({&selected, 1}, {&captured, 1}, error)) << error;
        captured.selection.object = remote;
        const nw::server::InspectionViewSnapshot snapshot{{7, 2, 1},
            {nw::ObjectID{499}, nw::ObjectType::area, 17}, {std::move(captured)}};
        std::string bytes;
        ASSERT_TRUE(nw::server::encode_inspection_views({&snapshot, 1}, {&bytes, 1}, error)) << error;
        const std::string_view wire = bytes;
        nw::server::InspectionViewSnapshot received;
        ASSERT_TRUE(nw::server::decode_inspection_views({&wire, 1}, {&received, 1}, error)) << error;
        ASSERT_TRUE(nw::toolset::publish_creature_sheet_inspections(runtime, received.views, error)) << error;
    }
    const auto render_model = [&] {
        model.dirty_all();
        context->Update();
        return rows->GetInnerRML();
    };
    runtime.gc()->collect_full();
    EXPECT_EQ(render_model(), native_markup);
    EXPECT_EQ(nw::kernel::objects().object_count(), object_count);
    EXPECT_FALSE(nw::kernel::objects().valid(remote));

    const nw::ObjectInspection server_sheet{{remote, nw::ObjectInspectionSurface::creature_sheet},
        {{"Identity <A>", "Name & title", "José <button>server</button>"},
            {"Identity <A>", "Empty", ""}, {"Rules", "Rank", "seventh"}}};
    ASSERT_TRUE(nw::toolset::publish_creature_sheet_inspections(runtime, {&server_sheet, 1}, error)) << error;
    const auto server_markup = render_model();
    EXPECT_NE(server_markup.find("José &lt;button&gt;server&lt;/button&gt;"), Rml::String::npos);
    EXPECT_NE(server_markup.find("Identity &lt;A&gt;"), Rml::String::npos);
    EXPECT_NE(server_markup.find("Name &amp; title"), Rml::String::npos);
    Rml::ElementList controls, sections, alternates;
    rows->GetElementsByTagName(controls, "button");
    rows->GetElementsByClassName(sections, "section");
    rows->GetElementsByClassName(alternates, "alternate");
    EXPECT_TRUE(controls.empty());
    EXPECT_EQ(sections.size(), 2);
    ASSERT_EQ(alternates.size(), 1);
    EXPECT_NE(alternates[0]->GetInnerRML().find("Empty"), Rml::String::npos);
    for (const auto source_object : {object, invalid}) {
        const auto ignored = runtime.execute_script("toolset.ui", "refresh_creature_sheet_model", {source_object});
        ASSERT_TRUE(ignored.ok()) << ignored.error_message;
        EXPECT_EQ(render_model(), server_markup);
    }

    // Boundary rejection is atomic, including storage capacity and presentation
    // headings. A bad reply must not release the external source's ownership.
    for (int failure = 0; failure < 10; ++failure) {
        auto rejected = server_sheet;
        if (failure == 0) { rejected.selection.surface = nw::ObjectInspectionSurface::details; }
        if (failure == 1) { rejected.selection.object.type = nw::ObjectType::door; }
        if (failure == 2) { rejected.selection.object.version = nw::ObjectHandle::max_version; }
        if (failure == 3) { rejected.selection.language = static_cast<nw::LanguageID>(UINT32_MAX); }
        if (failure == 4) { rejected.rows[0].value = std::string{"invalid\0text", 12}; }
        if (failure == 5) { rejected.rows[0].value = "\xff"; }
        if (failure == 6) { rejected.rows[0].value.assign(nw::object_inspection_text_limit + 1, 'x'); }
        if (failure == 7) { rejected.rows.assign(nw::object_inspection_rows_limit, {"Group", "Label", "Value"}); }
        if (failure == 8) { rejected.rows[0].value.reserve(nw::object_inspection_bytes_limit); }
        if (failure == 9) { rejected.rows[0].label.clear(); }
        EXPECT_FALSE(nw::toolset::publish_creature_sheet_inspections(runtime, {&rejected, 1}, error)) << failure;
        EXPECT_NE(error.find("[client/sheet]"), error.npos) << error;
        EXPECT_EQ(render_model(), server_markup) << failure;
    }
    const std::array duplicate{server_sheet, server_sheet};
    EXPECT_FALSE(nw::toolset::publish_creature_sheet_inspections(runtime, duplicate, error));
    EXPECT_EQ(render_model(), server_markup);
    ASSERT_TRUE(runtime.execute_script("toolset.ui", "refresh_creature_sheet_model", {object}).ok());
    EXPECT_EQ(render_model(), server_markup);

    // A valid empty sheet still owns the surface. Only explicit release permits
    // native refresh again; recreating the template does not change the source.
    const nw::ObjectInspection empty_sheet{server_sheet.selection, {}};
    ASSERT_TRUE(nw::toolset::publish_creature_sheet_inspections(runtime, {&empty_sheet, 1}, error)) << error;
    const auto empty_markup = render_model();
    ASSERT_TRUE(runtime.execute_script("toolset.ui", "refresh_creature_sheet_model", {object}).ok());
    EXPECT_EQ(render_model(), empty_markup);
    ASSERT_TRUE(nw::toolset::publish_creature_sheet_inspections(runtime, {&server_sheet, 1}, error)) << error;
    workspace->SetInnerRML("<template src=\"creature-workbench\"></template>");
    rows = document->GetElementById("creature_sheet_rows");
    ASSERT_NE(rows, nullptr);
    EXPECT_EQ(render_model(), server_markup);
    ASSERT_TRUE(nw::toolset::publish_creature_sheet_inspections(runtime, {}, error)) << error;
    EXPECT_EQ(render_model(), empty_markup);
    ASSERT_TRUE(runtime.execute_script("toolset.ui", "refresh_creature_sheet_model", {object}).ok());
    EXPECT_EQ(render_model(), native_markup);
    EXPECT_EQ(warning_capture.count, 0);
    EXPECT_EQ(nw::kernel::objects().object_count(), object_count);

    document->Close();
    model.shutdown();
    EXPECT_TRUE(Rml::RemoveContext("creature-sheet-data-model-test"));
    nw::kernel::objects().destroy(creature->handle());
}

TEST(ClientRmlSmallsDataModel, BridgeOwnsServerSheetAcrossSelectionDisconnectAndRuntimeReplacement)
{
    using namespace nw::toolset;
    KernelServiceScope kernel;
    RmlSmallsBridge bridge;
    WorkspaceState workspace;
    ToolsetBackend backend;
    backend.bind(&bridge, nullptr, &workspace);
    const auto unbind = create_scope_exit([] { script_command_host().bind(nullptr, nullptr); });
    ASSERT_TRUE(backend.initialize());
    auto* native = nw::kernel::objects().load_file<nw::Creature>("test_data/user/development/pl_agent_001.utc");
    auto* area = nw::kernel::objects().make<nw::Area>();
    ASSERT_NE(native, nullptr);
    ASSERT_NE(area, nullptr);
    const auto native_handle = native->handle();
    const auto area_handle = area->handle();
    nw::kernel::runtime().init_object_propsets(native_handle);
    bridge.publish_active_area(area_handle);
    bridge.publish_active_object(native_handle);

    NullRenderInterface renderer;
    RmlScope rml{renderer};
    ASSERT_TRUE(rml.initialized());
    const std::string source_root = ROLLNW_TEST_SOURCE_DIR;
    ASSERT_TRUE(Rml::LoadFontFace(source_root + "/tools/client/assets/fonts/inter/Inter-Regular.ttf"));
    auto* context = Rml::CreateContext("creature-sheet-bridge", {800, 600});
    ASSERT_NE(context, nullptr);
    RmlSmallsLanguageBinding language;
    RmlSmallsDataModel model;
    const std::array bindings{RmlSmallsGlobalBinding{"toolset", "toolset.ui", "rml_model"}};
    ASSERT_TRUE(model.initialize(*context, nw::kernel::runtime(), "toolset_presentation", bindings));
    ASSERT_TRUE(synchronize_smalls_view(bridge, &language, &model));
    const auto markup = "<rml><head><link type='text/template' href='tools/client/ui/creature_editor.rml' />"
                        "<script>from toolset.rmlui import { refresh_creature_sheet_model };"
                        "from toolset.creature_editor import { body_parts_refresh, close_body_part_options };</script>"
                        "<style>body, button, input { font-family: Inter; font-weight: normal; }</style></head>"
                        "<body data-model='toolset_presentation'><template src='creature-workbench'></template></body></rml>";
    Rml::ElementDocument* document = nullptr;
    const auto cleanup = create_scope_exit([&] {
        if (document) { document->Close(); }
        model.shutdown();
        EXPECT_TRUE(Rml::RemoveContext("creature-sheet-bridge"));
    });
    {
        CurrentPathScope source_directory{source_root};
        document = context->LoadDocumentFromMemory(markup);
    }
    ASSERT_NE(document, nullptr);
    document->Show();
    auto* rows = document->GetElementById("creature_sheet_rows");
    ASSERT_NE(rows, nullptr);
    const auto render = [&](RmlSmallsBridge& current) {
        EXPECT_TRUE(synchronize_smalls_view(current, &language, &model));
        context->Update(); // The application sync dirties the model, never this test.
        return rows->GetInnerRML();
    };
    const nw::ObjectInspection sheet{{native_handle, nw::ObjectInspectionSurface::creature_sheet},
        {{"Server", "Name", "External sheet"}}}; // Deliberate native/server handle collision.
    std::string error;
    auto invalid = sheet;
    invalid.selection.surface = nw::ObjectInspectionSurface::details;
    EXPECT_FALSE(bridge.publish_creature_sheet_inspections({&invalid, 1}, error));
    EXPECT_EQ(bridge.active_object(), native_handle);
    EXPECT_EQ(bridge.active_area(), area_handle);
    EXPECT_FALSE(bridge.take_presentation_change());

    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    EXPECT_EQ(bridge.active_object(), nw::ObjectHandle{});
    EXPECT_EQ(bridge.active_area(), nw::ObjectHandle{});
    EXPECT_FALSE(synchronize_smalls_view(bridge, nullptr, &model)); // Keep notification pending.
    EXPECT_FALSE(synchronize_smalls_view(bridge, &language, nullptr));
    const auto external_markup = render(bridge);
    EXPECT_NE(external_markup.find("External sheet"), external_markup.npos);
    EXPECT_FALSE(bridge.take_presentation_change());
    EXPECT_EQ(render(bridge), external_markup);
    EXPECT_FALSE(bridge.take_presentation_change());
    bridge.clear_active_object(native_handle); // Native destruction cannot claim the external source.
    EXPECT_EQ(render(bridge), external_markup);
    EXPECT_FALSE(bridge.take_presentation_change());
    refresh_smalls_view(document, bridge, &language, &model);
    EXPECT_EQ(render(bridge), external_markup);
    EXPECT_FALSE(bridge.publish_creature_sheet_inspections({&invalid, 1}, error));
    EXPECT_FALSE(bridge.take_presentation_change());
    EXPECT_EQ(render(bridge), external_markup);

    bridge.clear_active_object(); // Tab change / view invalidation.
    const auto empty_markup = render(bridge);
    EXPECT_EQ(empty_markup.find("External sheet"), empty_markup.npos);
    bridge.clear_active_object();
    EXPECT_FALSE(bridge.take_presentation_change());
    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    bridge.publish_active_object(native_handle);
    EXPECT_EQ(bridge.active_object(), native_handle);
    refresh_smalls_view(document, bridge, &language, &model);
    EXPECT_NE(render(bridge).find("Agent"), std::string::npos);
    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    bridge.publish_active_area(area_handle);
    EXPECT_EQ(bridge.active_area(), area_handle);
    EXPECT_EQ(render(bridge), empty_markup);

    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({}, error)) << error;
    EXPECT_EQ(render(bridge), empty_markup);
    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    backend.disconnect_workspace();
    EXPECT_EQ(render(bridge), empty_markup);
    EXPECT_FALSE(bridge.take_presentation_change());

    ASSERT_TRUE(bridge.publish_creature_sheet_inspections({&sheet, 1}, error)) << error;
    auto& services = nw::kernel::services();
    services.shutdown();
    services.start();
    RmlSmallsBridge replacement;
    backend.bind(&replacement, nullptr, &workspace);
    ASSERT_TRUE(backend.initialize());
    auto newer = sheet;
    newer.rows[0].value = "New runtime";
    ASSERT_TRUE(replacement.publish_creature_sheet_inspections({&newer, 1}, error)) << error;
    bridge.clear_active_object(); // Must not clear another generation's UI model.
    EXPECT_NE(render(replacement).find("New runtime"), std::string::npos);
    ASSERT_TRUE(bridge.initialize());
    bridge.clear_active_object(); // The old ownership was discarded, never adopted.
    EXPECT_NE(render(replacement).find("New runtime"), std::string::npos);
    services.shutdown();
    replacement.clear_active_object(); // Teardown must not bootstrap services.
    EXPECT_EQ(services.get<nw::smalls::Runtime>(), nullptr);
    ASSERT_TRUE(replacement.publish_creature_sheet_inspections({}, error)) << error;
    EXPECT_EQ(services.get<nw::smalls::Runtime>(), nullptr);
    services.start();
    EXPECT_EQ(render(replacement), empty_markup);
}

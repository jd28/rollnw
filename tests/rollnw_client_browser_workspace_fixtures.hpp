#pragma once

#include "appearance_view.hpp"
#include "area_map.hpp"
#include "area_object_editor.hpp"
#include "area_tile_editor.hpp"
#include "blueprint_edits.hpp"
#include "browser_appearance.hpp"
#include "browser_area_loading.hpp"
#include "browser_classes.hpp"
#include "browser_home.hpp"
#include "browser_record_candidates.hpp"
#include "browser_view.hpp"
#include "browser_workbench.hpp"
#include "client_edit_trace.hpp"
#include "client_input.hpp"
#include "client_null_render.hpp"
#include "client_preferences.hpp"
#include "creature_body_part_editor.hpp"
#include "creature_workbench_view.hpp"
#include "dialog_view.hpp"
#include "editor_input.hpp"
#include "inventory_workbench_view.hpp"
#include "loading_view.hpp"
#include "object_edits.hpp"
#include "object_list_presentation.hpp"
#include "object_workbench_view.hpp"
#include "rml_action_line_edit.hpp"
#include "script_commands.hpp"
#include "shell_view.hpp"
#include "smalls_rmlui.hpp"
#include "smalls_ui_v1.hpp"
#include "smalls_view.hpp"
#include "test_kernel_restore.hpp"
#include "workbench_information.hpp"
#include "workbench_text.hpp"
#include "workspace_view.hpp"
#include <nw/server/protocol.hpp>

#include <nw/kernel/Rules.hpp>
#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/log.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectComponentSystem.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/profiles/nwn1/toolset_visual.hpp>
#include <nw/resources/Erf.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/serialization/Gff.hpp>
#include <nw/serialization/GffBuilder.hpp>
#include <nw/serialization/component_propset_json.hpp>
#include <nw/server/protocol_json.hpp>
#include <nw/server/view_protocol.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <thread>
#include <tuple>

using namespace nw::toolset;

namespace {

using nw::test::NullRenderInterface;

class KernelServiceScope {
public:
    KernelServiceScope() { nw::kernel::services().start(); }
    ~KernelServiceScope()
    {
        nw::kernel::services().shutdown();
        nw::kernel::services().start();
    }
};

} // namespace

class ClientBrowserWorkspace : public ::testing::Test {
protected:
    void SetUp() override
    {
        Rml::SetRenderInterface(&renderer);
        initialized = Rml::Initialise();
        ASSERT_TRUE(initialized);
        std::ifstream input{source / "tools/client/assets/fonts/inter/Inter-Medium.ttf", std::ios::binary};
        font = {std::istreambuf_iterator<char>{input}, {}};
        ASSERT_FALSE(font.empty());
        ASSERT_TRUE(Rml::LoadFontFace({font.data(), font.size()}, "RollnwSans", Rml::Style::FontStyle::Normal,
            static_cast<Rml::Style::FontWeight>(500)));
        ASSERT_TRUE(Rml::LoadFontFace({font.data(), font.size()}, "RollnwMono", Rml::Style::FontStyle::Normal,
            Rml::Style::FontWeight::Normal));
        context = Rml::CreateContext("browser-workspace", {1200, 700});
        ASSERT_NE(context, nullptr);
        document = context->LoadDocument((source / "tools/client/ui/panel.rml").string());
        ASSERT_NE(document, nullptr);
        document->GetElementById("panel")->SetProperty("display", "flex");
        document->GetElementById("panel")->SetProperty("width", "320px");
        document->Show();
        context->Update();
    }

    void TearDown() override
    {
        if (context) { Rml::RemoveContext("browser-workspace"); }
        if (initialized) { Rml::Shutdown(); }
        Rml::SetRenderInterface(nullptr);
    }

    bool wait_for_workspace(ToolsetBackend& backend)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
        while (std::chrono::steady_clock::now() < deadline) {
            backend.poll_server_workspace();
            if (backend.take_recent_workspace()) { return true; }
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
        return false;
    }

    std::filesystem::path source{ROLLNW_TEST_SOURCE_DIR};
    NullRenderInterface renderer;
    std::vector<Rml::byte> font;
    bool initialized = false;
    Rml::Context* context = nullptr;
    Rml::ElementDocument* document = nullptr;
};

class ClientObjectWorkbench : public ClientBrowserWorkspace {
protected:
    virtual bool preload_runtime_modules() const { return true; }
    virtual bool restart_kernel_on_teardown() const { return true; }
    void SetUp() override
    {
        ClientBrowserWorkspace::SetUp();
        if (preload_runtime_modules()) {
            auto& runtime = nw::kernel::runtime();
            runtime.add_module_path("stdlib/core");
            runtime.add_module_path("stdlib/nwn1");
            runtime.add_module_path("stdlib/toolset");
            ASSERT_NE(runtime.load_module("core.creature"), nullptr);
            ASSERT_NE(runtime.load_module("core.item"), nullptr);
            ASSERT_NE(runtime.load_module("nwn1.propsets"), nullptr);
            ASSERT_NE(runtime.load_module("toolset.ui"), nullptr);
        }
        workspace.open_tab("first", "First", WorkspaceTabKind::preview);
        backend.bind(&bridge, &shell, &workspace);
        command.source = CommandSource::widget;
        command.workspace = &workspace;
        command.active_tab_id = workspace.active_tab_id();
    }
    void TearDown() override
    {
        script_command_host().bind(nullptr, nullptr);
        smalls_rmlui_host().clear_active_object();
        ClientBrowserWorkspace::TearDown();
        nw::kernel::services().shutdown();
        if (restart_kernel_on_teardown()) {
            nw::kernel::services().start();
        }
    }
    class Listener final : public Rml::EventListener {
    public:
        explicit Listener(ClientObjectWorkbench& fixture)
            : owner{fixture}
        {
        }
        void ProcessEvent(Rml::Event& event) override
        {
            process_object_workbench_change(event, owner.view, owner.workspace,
                owner.backend, owner.shell, owner.command);
        }
        ClientObjectWorkbench& owner;
    };
    void activate(nw::ObjectHandle object)
    {
        smalls_rmlui_host().publish_active_object(object);
        view.active_object_tab_id = workspace.active_tab_id();
        command.active_tab_id = workspace.active_tab_id();
        rebuild_object_workbench_snapshots(view, object);
    }
    void select_surface(ObjectWorkbenchSurface surface)
    {
        ObjectWorkbenchSurfaceClick click{.surface = surface};
        ASSERT_TRUE(apply_object_workbench_surface_click(click, view, document, backend));
        ASSERT_EQ(view.object_workbench_surface, surface);
    }
    void show_locstring_panel()
    {
        if (!view.locstring_row) {
            const auto row = std::ranges::find_if(view.object_details.rows,
                [](const auto& value) {
                    return value.editor == ObjectDetailsEditorKind::locstring;
                });
            ASSERT_NE(row, view.object_details.rows.end());
            view.locstring_row = static_cast<uint32_t>(
                row - view.object_details.rows.begin());
        }
        document->SetInnerRML("<div id='object_workbench' class='object_workbench' "
                              "style='position:absolute;width:600px;height:600px;'>"
                              "<span id='object_locstring_title'></span>"
                              "<div id='object_locstring_rows' style='width:400px;height:400px;'>"
                              "<div id='object_locstring_unavailable' class='object_locstring_mode'></div>"
                              "<div id='object_locstring_editor' class='object_locstring_mode'>"
                              "<div class='object_locstring_section'>Text source</div>"
                              "<button id='object_locstring_language' class='combobox_field object_locstring_source_field'>"
                              "<span id='object_locstring_language_value' class='combobox_value'></span>"
                              "<span class='combobox_arrow'></span></button>"
                              "<div id='object_locstring_strref_editor' class='object_locstring_mode'>"
                              "<div class='object_locstring_section'>Strref</div>"
                              "<input id='object_locstring_strref' class='object_locstring_strref_input' type='text' />"
                              "<div class='object_locstring_section object_locstring_preview_label'>Resolved TLK text</div>"
                              "<div id='object_locstring_resolved' class='object_locstring_resolved'></div></div>"
                              "<div id='object_locstring_text_editor' class='object_locstring_mode'>"
                              "<div id='object_locstring_gender' class='object_locstring_language_controls'>"
                              "<span class='object_locstring_section'>Gender</span>"
                              "<button id='object_locstring_gender_toggle' class='object_locstring_gender_toggle'></button></div>"
                              "<div class='object_locstring_section'>Authored text</div>"
                              "<textarea id='object_locstring_text' class='object_locstring_text_input'></textarea>"
                              "</div></div></div>"
                              "<div id='object_details_combobox_popup' "
                              "class='combobox_options combobox_popup object_details_combobox_popup'></div></div>");
        context->Update();
        ASSERT_TRUE(sync_object_details_window(document, view, workspace, true));
        context->Update();
    }
    bool select_locstring_source(int32_t key)
    {
        auto* field = document->GetElementById("object_locstring_language");
        if (!field) { return false; }
        auto click = capture_object_workbench_click(field, {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        if (!click || !std::holds_alternative<ObjectWorkbenchComboClick>(click->payload)
            || std::get<ObjectWorkbenchComboClick>(click->payload).kind
                != ObjectWorkbenchComboKind::locstring_source_open) { return false; }
        auto effect = apply_object_workbench_click(*click, document, view, workspace,
            backend, shell, command);
        if (effect.finish != ObjectWorkbenchClickFinish::locstring_source) { return false; }
        finish_object_workbench_click(effect, *click, document, view, workspace,
            nw::kernel::resman().generation());
        context->Update();
        Rml::ElementList options;
        document->GetElementsByClassName(options, "combobox_option");
        const auto found = std::ranges::find_if(options, [&](Rml::Element* option) {
            return option->GetAttribute<Rml::String>("data-key", "") == std::to_string(key);
        });
        if (found == options.end()) { return false; }
        click = capture_object_workbench_click(*found, {}, view, workspace,
            backend.module_generation(), nw::kernel::resman().generation());
        if (!click || !std::holds_alternative<ObjectWorkbenchComboClick>(click->payload)
            || std::get<ObjectWorkbenchComboClick>(click->payload).kind
                != ObjectWorkbenchComboKind::locstring_source_select) { return false; }
        effect = apply_object_workbench_click(*click, document, view, workspace,
            backend, shell, command);
        if (effect.finish != ObjectWorkbenchClickFinish::locstring_source) { return false; }
        finish_object_workbench_click(effect, *click, document, view, workspace,
            nw::kernel::resman().generation());
        context->Update();
        return true;
    }
    ObjectWorkbenchViewState view;
    WorkspaceState workspace;
    RmlSmallsBridge bridge;
    ShellController shell;
    ToolsetBackend backend;
    CommandContext command;
};

class ClientCreatureWorkbench : public ClientObjectWorkbench { };

class ClientExternalWorkbench : public ClientObjectWorkbench {
protected:
    void check_connected_feats(bool placed);
    void check_connected_classes(bool placed);
    void check_connected_encounters(bool placed);
    void SetUp() override
    {
        ClientObjectWorkbench::SetUp();
        workspace.open_area_tab("remote.caf.json", "Remote area");
        workspace.read_only = true;
        command.active_tab_id = workspace.active_tab_id();
    }

    void render()
    {
        std::string markup;
        if (workspace.active_tab()->kind == WorkspaceTabKind::home) {
            append_workspace_object_workbench_markup(markup, workspace, backend, view, AreaWorkspaceSurface::properties, nw::ObjectHandle{});
        } else {
            append_workspace_document_markup(markup, *workspace.active_tab(), workspace, backend, view,
                AreaWorkspaceSurface::objects, AreaTileEditorState{}, DialogViewState{}, nw::ObjectHandle{});
        }
        document->GetElementById("workspace_content")->SetInnerRML(markup);
        apply_shell_layout(document, shell, {});
        hydrate_object_workbench(document, view, workspace);
        context->Update();
        const auto synced = sync_object_details_window(document, view, workspace, true);
        if (view.object_workbench_surface == ObjectWorkbenchSurface::details) { ASSERT_TRUE(synced); }
        context->Update();
    }

    nw::ObjectInspection inspection{{{nw::ObjectID{40002}, nw::ObjectType::creature, 3}}, {{"Server group", "Property", "Server value"}}};
    std::string error;
};

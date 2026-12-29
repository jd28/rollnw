#pragma once

#include "area_tile_edits.hpp"
#include "blueprint_edits.hpp"
#include "blueprint_operations.hpp"
#include "blueprint_update_job.hpp"
#include "browser_metadata.hpp"
#include "browser_preview.hpp"
#include "browser_session.hpp"
#include "command_bus.hpp"
#include "creature_body_part_editor.hpp"
#include "item_editor.hpp"
#include "item_editor_data_model.hpp"
#include "project.hpp"
#include "rml_smalls_bridge.hpp"
#include "shell_controller.hpp"
#include "startup_models.hpp"
#include "terminal.hpp"
#include "workspace.hpp"
#ifdef ROLLNW_WITH_SERVER
#include "browser_connection.hpp"
#include "local_server.hpp"
#endif

#include <nw/kernel/Kernel.hpp>
#include <nw/server/protocol.hpp>
#include <nw/server/workspace_protocol.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nw::toolset {

struct EncounterSpawnEdit;
struct EncounterSpawnPointBatchEdit;
struct SoundResourceEdit;
struct SoundRadiusEdit;
struct ItemPlacement;
struct ObjectTransformEdit;
struct StoreItemPlacement;
struct AppearanceViewState;
struct BrowserAuthoring;
struct PlayQuickbar;

[[nodiscard]] const CommandSpec& quickbar_auto_hide_command();

struct RecentModuleEntry {
    std::string name;
    std::string path;
};

struct LoadedAreaEntry {
    std::string name;
    std::string resref;
    std::string resource;
    std::filesystem::path map_path;
    bool map_pending = false;
};

struct AreaMapUpdate {
    std::string resref;
    std::filesystem::path map_path; // Empty after a failed map; diagnostic is in the shell.
};

// One owner-thread poll returns an owned batch of map results. Map
// completion updates thumbnails; only lifecycle/tab changes rebuild a workspace.
struct ServerWorkspaceUpdates {
    bool workspace_changed = false;
    std::vector<AreaMapUpdate> area_maps;
    std::optional<std::string> preview_actor; // Empty path asks the user to choose a creature.
};

class ToolsetBackend {
public:
    void bind(RmlSmallsBridge* bridge, ShellController* shell, WorkspaceState* workspace) noexcept;
    // The client owns the same bar across preview, live sessions and actor changes.
    void bind_quickbar(PlayQuickbar& bar, std::filesystem::path overrides);
    void bind_server_variables(CommandBus::Handler handler) { server_variables_ = std::move(handler); }
    void bind_server_class_commands(CommandBus::Handler handler) { server_class_commands_ = std::move(handler); }
    void bind_server_spells(CommandBus::Handler handler) { server_spells_ = std::move(handler); }
    void bind_server_inventory(CommandBus::Handler handler) { server_inventory_ = std::move(handler); }
    void bind_server_lists(CommandBus::Handler handler) { server_lists_ = std::move(handler); }
    void bind_server_appearances(CommandBus::Handler handler) { server_appearances_ = std::move(handler); }
    void bind_server_feats(CommandBus::Handler handler) { server_feats_ = std::move(handler); }
    void bind_server_transforms(CommandBus::Handler handler) { server_transforms_ = std::move(handler); }
    void bind_server_member_edits(CommandBus::Handler handler) { server_member_edits_ = std::move(handler); }
    bool initialize();
    CommandResult connect_workspace(const std::filesystem::path& config_path);
    CommandResult open_recent_workspace(const RecentProjectEntry& target,
        const std::filesystem::path& client_executable, const std::filesystem::path& session_root);
    void disconnect_workspace();
    std::optional<RecentProjectEntry> take_recent_workspace();
    const RecentProjectEntry& workspace_target() const noexcept { return server_target_; }
    // Connection-owned request state; borrow only until the next poll/transition.
    const BrowserMetadata& server_metadata() const noexcept { return server_metadata_; }
    BrowserSession& server_session() noexcept { return browser_session_; }
    const BrowserSession& server_session() const noexcept { return browser_session_; }
    BrowserViews* server_views() noexcept;
    const BrowserViews* server_views() const noexcept;
    [[nodiscard]] bool server_low_rtt() const noexcept;
    BrowserAuthoring* server_authoring() noexcept;
    BrowserPreview* server_preview() noexcept;
    void set_server_selected_object(ObjectHandle object) noexcept { server_selected_object_ = object; }
    [[nodiscard]] ObjectHandle server_selected_object() const noexcept { return server_selected_object_; }
    CommandResult set_server_preview_test_actor(std::string_view relative_path);
    CommandResult request_server_preview_test_actor();
    CommandResult submit_server_lifecycle(server::WorkspaceLifecycleRequest request, std::string pending_message);
    uint64_t server_area_open() const noexcept { return server_area_open_; }
    ServerWorkspaceUpdates poll_server_workspace();
    bool read_only() const noexcept { return !browser_session_.directory.empty(); }
    bool server_workspace() const noexcept { return !server_target_.path.empty(); }
    bool workspace_loading() const noexcept
    {
        return (browser_session_.phase >= BrowserPhase::connecting && browser_session_.phase <= BrowserPhase::finalize)
            || (browser_session_.phase == BrowserPhase::ready
                && (server_metadata_.phase == BrowserMetadataPhase::discovering || server_metadata_.phase == BrowserMetadataPhase::loading));
    }
    void set_resource_release(std::function<void()> release) { release_resources_ = std::move(release); }
    void request_area_maps(std::span<const LoadedAreaEntry> areas);
    // Sorted, owned choices exclude every class assigned to this live Creature.
    static bool load_creature_class_choices(ObjectHandle object,
        std::vector<CommandPromptChoice>& choices, std::string& error);
    bool initialize_item_editor_data_model(Rml::Context& context);
    void sync_external_item_appearance(const AppearanceViewState* input);
    bool apply_item_editor_pending_focus(Rml::ElementDocument* document);
    void shutdown_item_editor_data_model();

    [[nodiscard]] std::vector<RecentModuleEntry> list_modules(std::string_view query, size_t limit = 16) const;
    [[nodiscard]] std::vector<LoadedAreaEntry> list_areas(std::string_view query) const;
    // The active Area edit is a true singleton. Update the matching cached
    // catalog row by resref; callers rebuild filtered/sorted views only when
    // this returns true.
    [[nodiscard]] bool update_loaded_area_label(
        std::string_view resref, std::string_view label);
    // Save results provide the exact derived-map paths written on disk.
    // Existing regular files matching loaded project areas update the cached
    // catalog row; missing and unrelated paths are dropped.
    [[nodiscard]] size_t update_loaded_area_maps(
        std::span<const std::filesystem::path> paths);
    [[nodiscard]] ProjectTreeResult list_project_tree(std::string_view query) const;
    [[nodiscard]] ProjectModuleSummary project_module_summary() const;
    [[nodiscard]] std::vector<CommandSpec> list_commands(std::string_view query) const;
    [[nodiscard]] bool has_command(std::string_view command_id) const;
    [[nodiscard]] std::filesystem::path current_project_dir() const;
    [[nodiscard]] ObjectHandle module_object() const noexcept;
    [[nodiscard]] uint64_t module_generation() const noexcept;
    [[nodiscard]] bool blueprint_operation_active() const noexcept { return !blueprint_operation_.empty() || blueprint_live_updates_.has_value() || !server_reference_op_id_.empty(); }
    [[nodiscard]] bool blueprint_worker_active() const noexcept { return blueprint_job_.active(); }
    [[nodiscard]] bool blueprint_publication_pending() const noexcept;
    [[nodiscard]] const BlueprintOperationProgress& blueprint_progress() const noexcept { return blueprint_progress_; }
    [[nodiscard]] const std::vector<std::filesystem::path>& blueprint_updated_documents() const noexcept { return blueprint_updated_documents_; }
    std::optional<CommandResult> poll_blueprint_updates(const std::filesystem::path& executable);

    CommandResult open_module(std::string_view module_path);
    CommandResult open_project(std::string_view project_path,
        kernel::ModuleLoadProgressSink progress = {});
    CommandResult execute_command(std::string_view command_id, const std::vector<std::string_view>& args, CommandContext context);
    CommandResult execute_command(CommandInvocation invocation, CommandContext context);
    CommandResult place_area_objects(ObjectHandle area,
        std::span<const ObjectHandle> objects,
        CommandContext context);
    CommandResult transform_area_object(
        ObjectTransformEdit edit, CommandContext context);
    CommandResult edit_area_tiles(
        AreaTileEditBatch edit, std::string label, CommandContext context);
    CommandResult erase_area_tiles(
        AreaTileEraseEditBatch edit, std::string label, CommandContext context);
    CommandResult place_creature_items(ObjectHandle creature,
        std::span<const ItemPlacement> placements,
        CommandContext context);
    CommandResult edit_creature_inventory(CreatureInventoryEditBatch edit, CommandContext context);
    CommandResult place_items(ObjectHandle owner,
        std::span<const ItemPlacement> placements,
        CommandContext context);
    CommandResult place_store_items(ObjectHandle store,
        std::span<const StoreItemPlacement> placements,
        CommandContext context);
    CommandResult replace_encounter_spawns(
        EncounterSpawnEdit edit, std::string label, CommandContext context);
    CommandResult replace_sound_resources(SoundResourceEdit edit,
        std::string label,
        CommandContext context);
    CommandResult resize_sound_radius(
        SoundRadiusEdit edit, CommandContext context);
    CommandResult replace_encounter_spawn_points(
        EncounterSpawnPointBatchEdit edit, CommandContext context);
    [[nodiscard]] TerminalCompletionResult complete_console_command(std::string_view line, size_t cursor_byte_position) const;
    [[nodiscard]] bool is_open_module_dialog_invocation(std::string_view line) const;
    [[nodiscard]] bool is_open_project_dialog_invocation(std::string_view line) const;
    CommandResult console_execute(std::string_view line, CommandContext context);
    CommandResult live_console_execute(std::string_view line);

private:
    enum class BlueprintReferenceScope : uint8_t {
        none,
        current_area,
        module,
    };

    enum class BlueprintUpdatePhase : uint8_t {
        none,
        prepare_live,
        prepare,
        commit,
        restore,
        finalize,
    };

    [[nodiscard]] static std::string_view worker_phase_name(
        BlueprintUpdatePhase phase) noexcept;
    static bool load_creature_choices(CommandPromptField& field,
        std::string_view function, std::string& error);
    void register_native_commands();
    void register_native_command(CommandSpec spec, CommandBus::Handler handler);
    void register_hidden_editor_command(std::string id, CommandFlags effects, CommandBus::Handler handler);
    void register_editor_commands();
    void register_shell_commands();
    void register_property_commands();
    void register_object_commands();

    CommandBus::Handler server_feats_;
    CommandBus::Handler server_spells_;
    CommandBus::Handler server_inventory_;
    CommandBus::Handler server_lists_;
    CommandBus::Handler server_appearances_;
    CommandBus::Handler server_class_commands_;
    CommandBus::Handler server_transforms_;
    CommandBus::Handler server_member_edits_;
    CommandBus::Handler server_variables_;
    void register_browser_commands();
    void register_area_commands();
    void register_blueprint_commands();
    void register_blueprint_reference_commands();
    void register_blueprint_command(std::string id, std::string title,
        CommandBus::Handler handler, CommandFlags flags);
    CommandResult scan_blueprint_references(BlueprintReferenceScope scope);
    CommandResult finalize_blueprint_updates();
    bool reload_blueprint_documents(std::span<const std::string> tab_ids, std::string& error);
    CommandResult show_blueprint_form(BlueprintWriteKind kind, ResourceType::type type);
    CommandResult submit_blueprint_form(const CommandInvocation& invocation, CommandContext& context);
    CommandResult commit_blueprint_writes();
    CommandResult open_area_document(std::string resource, std::string title,
        const CommandInvocation& invocation);
    CommandResult show_new_area_form();
    CommandResult submit_new_area_form(
        const CommandInvocation& invocation, CommandContext& context);
    CommandResult delete_current_area(const CommandInvocation& invocation);
    void refresh_loaded_project_areas();
    bool refresh_creature_body_part_editor();
    bool refresh_item_editor();
    bool ensure_data_object_editor_lists();
    [[nodiscard]] std::string data_object_list_key_prefix() const;
    [[nodiscard]] bool creature_body_part_editor_is_current() const noexcept;
    [[nodiscard]] bool item_editor_is_current() const noexcept;

    struct TransparentStringHash {
        using is_transparent = void;
        size_t operator()(std::string_view value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
        size_t operator()(const std::string& value) const noexcept
        {
            return std::hash<std::string_view>{}(value);
        }
    };
    void rebuild_area_tile_catalog_index();

    RmlSmallsBridge* bridge_ = nullptr;
    ShellController* shell_ = nullptr;
    WorkspaceState* workspace_ = nullptr;
    CommandBus command_bus_;
    BrowserSession browser_session_;
    BrowserMetadata server_metadata_;
    std::vector<uint32_t> visible_area_maps_; // Current requested Home rows; no image work for hidden rows.
    std::unordered_map<std::string, uint32_t, TransparentStringHash, std::equal_to<>> area_tile_catalog_ids_;
    uint64_t server_area_open_ = 0;           // Explicit Area/blueprint opens, including retries of the same catalog row.
    StartupModels startup_models_;
    RecentProjectEntry server_target_;
    std::optional<RecentProjectEntry> server_recent_;
    std::filesystem::path client_executable_;
    std::function<void()> release_resources_;
    CommandResult open_server_resource(std::string_view path);
    bool finalize_server_resources();
#ifdef ROLLNW_WITH_SERVER
    CommandResult begin_server_connection(uint16_t port, const server::AccessToken& token);
    LocalServer local_server_;
    BrowserConnection browser_connection_;
#endif
    TerminalDispatcher terminal_;
    CreatureBodyPartEditor creature_body_part_editor_;
    ItemEditor item_editor_;
    ItemEditorDataModel item_editor_data_model_;
    uint64_t data_object_list_generation_ = 0;
    mutable std::vector<LoadedAreaEntry> loaded_areas_;
    std::filesystem::path current_project_dir_;
    ObjectHandle module_object_{};
    uint64_t module_generation_ = 0;

    struct BlueprintForm {
        BlueprintWriteKind kind;
        ResourceType::type type;
        ObjectHandle source;
        uint64_t module_generation;
        CommandPrompt prompt;
    };
    std::optional<BlueprintForm> blueprint_form_;
    std::optional<PreparedBlueprintWrites> blueprint_writes_;
    std::vector<BlueprintWriteResult> blueprint_write_results_;
    Resource blueprint_reference_source_;
    std::filesystem::path blueprint_reference_area_;
    BlueprintReferenceScope blueprint_reference_scope_ = BlueprintReferenceScope::none;
    std::vector<std::string> blueprint_dirty_tabs_;
    BlueprintUpdateJob blueprint_job_;
    std::optional<LiveBlueprintUpdates> blueprint_live_updates_;
    std::filesystem::path blueprint_operation_;
    BlueprintUpdatePhase blueprint_pending_phase_ = BlueprintUpdatePhase::none;
    BlueprintUpdatePhase blueprint_running_phase_ = BlueprintUpdatePhase::none;
    BlueprintOperationProgress blueprint_progress_;
    std::vector<std::filesystem::path> blueprint_updated_documents_;
    uint64_t blueprint_progress_poll_time_ = 0;
    ObjectHandle server_selected_object_{};
    ObjectHandle server_update_source_{};
    std::string server_lifecycle_open_path_;
    std::string server_reference_op_id_;
};

} // namespace nw::toolset

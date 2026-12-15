#include "toolset_backend_internal.hpp"

namespace nw::toolset {
using namespace backend_detail;

namespace backend_detail {
std::string to_lower_ascii(std::string_view value)
{
    std::string out;
    out.reserve(value.size());
    for (const unsigned char ch : value) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

bool contains_casefold(std::string_view haystack, std::string_view needle)
{
    if (needle.empty()) {
        return true;
    }
    const std::string hay = to_lower_ascii(haystack);
    const std::string ndl = to_lower_ascii(needle);
    return hay.find(ndl) != std::string::npos;
}

bool is_blank_ascii(std::string_view value)
{
    for (const unsigned char ch : value) {
        if (!std::isspace(ch)) {
            return false;
        }
    }
    return true;
}

bool project_module_locstring_editable(
    const ObjectLocStringTarget& target,
    const std::filesystem::path& project_dir,
    std::string& diagnostic)
{
    if (target.storage != ObjectTextStorage::module_name
        && target.storage != ObjectTextStorage::module_description) {
        return true;
    }
    const auto path = project_module_resource_path(project_dir);
    if (path && path->extension() == ".json") { return true; }
    diagnostic = "Module localized strings require a JSON module resource inside the active project";
    return false;
}

std::optional<uint32_t> parse_positive_u32(std::string_view value)
{
    std::string text{value};
    char* end = nullptr;
    errno = 0;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE || parsed == 0
        || parsed > std::numeric_limits<uint32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(parsed);
}

std::optional<uint32_t> parse_u32(std::string_view value)
{
    std::string text{value};
    char* end = nullptr;
    errno = 0;
    const unsigned long parsed = std::strtoul(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE
        || parsed > std::numeric_limits<uint32_t>::max()) {
        return std::nullopt;
    }
    return static_cast<uint32_t>(parsed);
}

std::optional<int32_t> parse_i32(std::string_view value)
{
    int32_t parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) {
        return std::nullopt;
    }
    return parsed;
}

std::optional<UiListSelection> parse_list_selection(
    const CommandInvocation& invocation)
{
    const std::string list_id = command_arg_string(invocation.args, 0);
    const std::string key = command_arg_string(invocation.args, 1);
    const auto index = parse_i32(command_arg_string(invocation.args, 2));
    if (list_id.empty() || key.empty() || !index) {
        return std::nullopt;
    }
    return UiListSelection{
        .list_id = list_id,
        .key = key,
        .index = *index,
        .cell = -1,
    };
}

std::optional<bool> parse_assignment(std::string_view value)
{
    if (value == "1" || value == "true" || value == "on") {
        return true;
    }
    if (value == "0" || value == "false" || value == "off") {
        return false;
    }
    return std::nullopt;
}

std::optional<float> parse_finite_f32(std::string_view value)
{
    const auto parsed = nw::string::from<float>(value);
    if (!parsed || !std::isfinite(*parsed)) {
        return std::nullopt;
    }
    return *parsed;
}

std::optional<ObjectVariableType> parse_object_variable_type(std::string_view value)
{
    const std::string normalized = to_lower_ascii(value);
    if (normalized == "1" || normalized == "integer" || normalized == "int") {
        return ObjectVariableType::integer;
    }
    if (normalized == "2" || normalized == "float" || normalized == "floating") {
        return ObjectVariableType::floating;
    }
    if (normalized == "3" || normalized == "string") {
        return ObjectVariableType::string;
    }
    return std::nullopt;
}

std::optional<ObjectVariableRecord> find_object_variable(
    ObjectHandle object,
    std::string_view name,
    ObjectVariableType type,
    std::string& diagnostic)
{
    ObjectVariableSnapshot snapshot;
    snapshot_object_variables(object, snapshot);
    if (snapshot.status != ObjectVariableSnapshotStatus::ready) {
        diagnostic = snapshot.diagnostic.empty()
            ? "Object variable data is unavailable"
            : std::move(snapshot.diagnostic);
        return std::nullopt;
    }
    const auto found = std::find_if(snapshot.rows.begin(), snapshot.rows.end(),
        [&](const ObjectVariableSnapshotRow& row) {
            return row.variable.name == name && row.variable.type == type;
        });
    if (found == snapshot.rows.end()) {
        diagnostic = "Object variable row is stale or missing";
        return std::nullopt;
    }
    return found->variable;
}

ObjectVariableRecord default_object_variable_record(
    std::string name, ObjectVariableType type)
{
    ObjectVariableRecord record;
    record.name = std::move(name);
    record.type = type;
    return record;
}

std::optional<ActiveTransform> active_transform(const RmlSmallsBridge* bridge)
{
    if (!bridge) {
        return std::nullopt;
    }
    const ObjectHandle object = bridge->active_object();
    if (object.type != ObjectType::creature && object.type != ObjectType::placeable
        && object.type != ObjectType::item) {
        return std::nullopt;
    }
    const auto* spatial = kernel::objects().components().find_spatial(object);
    if (!spatial) {
        return std::nullopt;
    }
    return ActiveTransform{
        .object = object,
        .state = {
            .position = spatial->position,
            .orientation = spatial->orientation,
            .scale = spatial->scale,
        },
    };
}

std::optional<bool> creature_has_feat(smalls::Runtime& runtime, ObjectHandle object, uint32_t feat_id)
{
    if (object.type != ObjectType::creature || feat_id > static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
        return std::nullopt;
    }

    smalls::Value object_value = smalls::Value::make_object(object);
    object_value.type_id = runtime.object_subtype_for_tag(object.type);
    Vector<smalls::Value> args;
    args.push_back(object_value);
    args.push_back(smalls::Value::make_int(static_cast<int32_t>(feat_id)));
    const auto result = runtime.execute_script("nwn1.creature_state", "has_feat", args);
    if (!result.ok() || result.value.type_id != runtime.bool_type()) {
        return std::nullopt;
    }
    return result.value.data.bval;
}

std::string_view display_name_or_resref(const LoadedAreaEntry& area)
{
    return is_blank_ascii(area.name) ? std::string_view(area.resref) : std::string_view(area.name);
}

void append_project_areas(const ProjectTreeNode& node,
    const std::filesystem::path& project_dir,
    std::vector<LoadedAreaEntry>& areas)
{
    if (node.kind == ProjectTreeNodeKind::area) {
        const nw::Resource resource = nw::Resource::from_path(node.relative_path, false);
        if (resource.valid()) {
            const auto map_path = project_area_map_path(project_dir, resource.resref.view());
            std::error_code ec;
            areas.push_back(LoadedAreaEntry{
                .name = node.label,
                .resref = std::string{resource.resref.view()},
                .resource = node.relative_path.generic_string(),
                .map_path = std::filesystem::is_regular_file(map_path, ec)
                    ? map_path
                    : std::filesystem::path{},
            });
        }
        return;
    }

    for (const auto& child : node.children) {
        append_project_areas(child, project_dir, areas);
    }
}

bool is_module_container(const std::filesystem::directory_entry& entry)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    if (entry.is_directory(ec)) {
        return fs::exists(entry.path() / "module.ifo", ec)
            || fs::exists(entry.path() / "module.ifo.json", ec)
            || fs::exists(entry.path() / "shared" / "module.ifo", ec)
            || fs::exists(entry.path() / "shared" / "module.ifo.json", ec);
    }

    if (!entry.is_regular_file(ec)) {
        return false;
    }

    const auto ext = entry.path().extension().string();
    return ext == ".mod" || ext == ".zip";
}

bool relative_path_escapes_root(const std::filesystem::path& relative)
{
    for (const auto& part : relative) {
        if (part == "..") {
            return true;
        }
    }
    return false;
}

CommandResult command_result(CommandStatus status, std::string message, CommandOutputChannel channel)
{
    CommandResult result;
    result.status = status;
    result.message = std::move(message);
    result.output_channel = channel;
    return result;
}

CommandContext context_with_backend_defaults(CommandContext context, WorkspaceState* workspace)
{
    context.workspace = workspace;
    if (context.active_tab_id.empty() && workspace) {
        context.active_tab_id = workspace->active_tab_id();
    }
    return context;
}

} // namespace backend_detail

void ToolsetBackend::bind(RmlSmallsBridge* bridge, ShellController* shell, WorkspaceState* workspace) noexcept
{
    bridge_ = bridge;
    shell_ = shell;
    workspace_ = workspace;
    script_command_host().bind(&command_bus_, workspace_);
    register_native_commands();
}

bool ToolsetBackend::initialize()
{
    if (!bridge_ || !bridge_->initialize()) {
        return false;
    }
    return ensure_data_object_editor_lists();
}

bool ToolsetBackend::initialize_item_editor_data_model(Rml::Context& context)
{
    const bool initialized = item_editor_data_model_.initialize(context,
        [this](std::string_view command,
            std::span<const int32_t> arguments,
            std::string& diagnostic) {
            std::vector<std::string> storage;
            storage.reserve(arguments.size());
            for (const int32_t value : arguments) {
                storage.push_back(std::to_string(value));
            }
            std::vector<std::string_view> views;
            views.reserve(storage.size());
            for (const auto& value : storage) {
                views.push_back(value);
            }

            CommandContext command_context{
                .source = CommandSource::widget,
                .workspace = workspace_,
            };
            auto result = execute_command(
                command, views, std::move(command_context));
            if (result.should_log() && shell_) {
                shell_->append_output(
                    command_output_channel_name(result.output_channel),
                    result.message);
            }
            const bool accepted = result.ok() || result.status == CommandStatus::pending;
            if (!accepted) {
                diagnostic = result.message;
            }
            return accepted;
        });
    if (initialized) {
        item_editor_data_model_.refresh(item_editor_.appearance_input());
    }
    return initialized;
}

bool ToolsetBackend::apply_item_editor_pending_focus(
    Rml::ElementDocument* document)
{
    return item_editor_data_model_.apply_pending_focus(document);
}

void ToolsetBackend::sync_external_item_appearance(const AppearanceViewState* input)
{
    if (!input) {
        item_editor_data_model_.release_external();
        return;
    }
    ItemEditorAppearanceInput values{.object = input->appearance_object};
    const bool editable = input->received && input->received->item_model_options_source
        && input->received->item_model_candidate_source && input->received->item_reset_candidate_source
        && input->received->item_color_candidate_source;
    if (input->received) {
        values.parts = input->received->item_parts;
        values.colors = input->received->item_colors;
    }
    if (editable) {
        if (input->item_color_part >= -1) {
            values.mode = ItemEditorAppearanceMode::color;
            values.color_part = input->item_color_part;
            values.color_channel = input->item_color_channel;
        } else if (input->item_model_popup_open && input->item_model_part >= 0) {
            values.mode = ItemEditorAppearanceMode::model;
            values.model_part = input->item_model_part;
            values.model_axis = input->item_model_axis;
        } else {
            values.mode = ItemEditorAppearanceMode::main;
            values.model_part = input->item_model_part;
            values.model_axis = input->item_model_axis;
        }
    }
    const std::string_view diagnostic = !input->appearance_diagnostic.empty()
        ? std::string_view{input->appearance_diagnostic}
        : (input->received ? std::string_view{} : std::string_view{"Loading appearance..."});
    item_editor_data_model_.refresh_external(values, input->appearance_publication, diagnostic, editable, input->item_ui_revision);
}

void ToolsetBackend::shutdown_item_editor_data_model()
{
    item_editor_data_model_.shutdown();
}

bool ToolsetBackend::refresh_creature_body_part_editor()
{
    auto& host = ui_v1_host();
    if (host.externally_owned("creature.appearance.body_parts")) { return true; }
    if (!bridge_) {
        return creature_body_part_editor_.clear(host);
    }
    const ObjectHandle object = bridge_->active_object();
    const auto snapshot = creature_body_part_editor_snapshot(
        kernel::runtime(), object);
    if (!snapshot || snapshot->assembly < 0) {
        return creature_body_part_editor_.clear(host);
    }
    return creature_body_part_editor_.refresh(
        CreatureBodyPartEditorInput{
            .object = object,
            .assembly = snapshot->assembly,
            .values = snapshot->values,
        },
        kernel::rules().creature_body_parts,
        host);
}

bool ToolsetBackend::refresh_item_editor()
{
    if (item_editor_data_model_.external()) { return true; }
    const ObjectHandle object = bridge_ ? bridge_->active_object() : ObjectHandle{};
    if (!item_editor_.refresh(kernel::runtime(), object, ui_v1_host())) {
        return false;
    }
    item_editor_data_model_.refresh(item_editor_.appearance_input());
    return true;
}

bool ToolsetBackend::ensure_data_object_editor_lists()
{
    auto& host = ui_v1_host();
    if (data_object_list_generation_ == host.generation()) {
        return true;
    }

    static constexpr std::array<std::string_view, 3> list_ids{
        "data.encounter.spawns",
        "data.sound.resources",
        "data.store.inventory",
    };
    static constexpr UiListConfig config{
        .row_height = 34,
        .overscan = 6,
        .columns = 1,
    };
    for (const auto list_id : list_ids) {
        if (!host.contains(list_id)
            && !host.create(std::string{list_id}, config)) {
            return false;
        }
        if (!host.set_visible(list_id, true)) {
            return false;
        }
    }

    data_object_list_generation_ = host.generation();
    return true;
}

bool ToolsetBackend::creature_body_part_editor_is_current() const noexcept
{
    return bridge_
        && !ui_v1_host().externally_owned("creature.appearance.body_parts")
        && creature_body_part_editor_.object().type == ObjectType::creature
        && bridge_->active_object() == creature_body_part_editor_.object();
}

std::string ToolsetBackend::data_object_list_key_prefix() const
{
    const auto object = bridge_ ? bridge_->active_object() : ObjectHandle{};
    if (!kernel::objects().valid(object)) {
        return {};
    }
    // One active workbench supplies the context for its indexed presentation rows.
    return fmt::format("{}:{}:{}:", kernel::services().generation(),
        object.to_ull(), object_mutation_state().epoch);
}

bool ToolsetBackend::item_editor_is_current() const noexcept
{
    return !item_editor_data_model_.external() && bridge_ && item_editor_.object().type == ObjectType::item
        && bridge_->active_object() == item_editor_.object();
}

std::vector<RecentModuleEntry> ToolsetBackend::list_modules(std::string_view query, size_t limit) const
{
    if (!bridge_) {
        return {};
    }

    namespace fs = std::filesystem;

    struct ModulePath {
        fs::path path;
        fs::file_time_type mtime{};
    };

    std::vector<ModulePath> candidates;

    std::vector<fs::path> roots;
    roots.reserve(6);

    const auto& cfg_install = nw::kernel::config().install_path();
    const auto& cfg_user = nw::kernel::config().user_path();
    if (!cfg_install.empty()) {
        roots.push_back(cfg_install / "modules");
    }
    if (!cfg_user.empty()) {
        roots.push_back(cfg_user / "modules");
    }

    if (auto env_root = std::getenv("NWN_ROOT")) {
        if (*env_root) {
            roots.push_back(fs::path(env_root) / "modules");
        }
    }
    if (auto env_home = std::getenv("NWN_HOME")) {
        if (*env_home) {
            roots.push_back(fs::path(env_home) / "modules");
        }
    }

    const auto detected = nw::probe_nwn_install(nw::kernel::config().version());
    if (!detected.install.empty()) {
        roots.push_back(detected.install / "modules");
    }
    if (!detected.user.empty()) {
        roots.push_back(detected.user / "modules");
    }

    std::unordered_set<std::string> seen_roots;
    seen_roots.reserve(roots.size());
    std::vector<fs::path> unique_roots;
    unique_roots.reserve(roots.size());
    for (const auto& root : roots) {
        if (root.empty()) {
            continue;
        }
        std::error_code ec;
        const auto normalized = fs::weakly_canonical(root, ec);
        const fs::path key_path = ec ? root.lexically_normal() : normalized;
        const std::string key = key_path.string();
        if (key.empty() || !seen_roots.insert(key).second) {
            continue;
        }
        unique_roots.push_back(key_path);
    }

    for (const auto& root : unique_roots) {
        std::error_code ec;
        if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) {
            continue;
        }

        for (const auto& entry : fs::directory_iterator(root, ec)) {
            if (ec || !is_module_container(entry)) {
                continue;
            }

            auto modified = fs::file_time_type::min();
            modified = entry.last_write_time(ec);
            candidates.push_back({entry.path(), modified});
        }
    }

    std::sort(candidates.begin(), candidates.end(), [](const ModulePath& lhs, const ModulePath& rhs) {
        return lhs.mtime > rhs.mtime;
    });

    if (limit > 0 && candidates.size() > limit) {
        candidates.resize(limit);
    }

    std::vector<RecentModuleEntry> modules;
    modules.reserve(candidates.size());
    for (const auto& candidate : candidates) {
        modules.push_back({candidate.path.stem().string(), candidate.path.string()});
    }

    if (query.empty()) {
        return modules;
    }

    modules.erase(std::remove_if(modules.begin(), modules.end(), [query](const RecentModuleEntry& mod) {
        return !contains_casefold(mod.name, query) && !contains_casefold(mod.path, query);
    }),
        modules.end());
    return modules;
}

std::vector<CommandSpec> ToolsetBackend::list_commands(std::string_view query) const
{
    auto commands = command_bus_.list_commands();
    if (query.empty()) {
        return commands;
    }

    commands.erase(std::remove_if(commands.begin(), commands.end(), [query](const CommandSpec& cmd) {
        if (contains_casefold(cmd.id, query)
            || contains_casefold(cmd.title, query)
            || contains_casefold(cmd.description, query)
            || contains_casefold(cmd.usage, query)
            || contains_casefold(cmd.category, query)) {
            return false;
        }

        for (const auto& alias : cmd.aliases) {
            if (contains_casefold(alias, query)) {
                return false;
            }
        }
        return true;
    }),
        commands.end());
    return commands;
}

std::vector<LoadedAreaEntry> ToolsetBackend::list_areas(std::string_view query) const
{
    if (!bridge_) {
        return {};
    }

    auto areas = loaded_areas_;
    if (!query.empty()) {
        areas.erase(std::remove_if(areas.begin(), areas.end(), [query](const LoadedAreaEntry& area) {
            return !contains_casefold(area.name, query) && !contains_casefold(area.resref, query);
        }),
            areas.end());
    }

    std::sort(areas.begin(), areas.end(), [](const LoadedAreaEntry& lhs, const LoadedAreaEntry& rhs) {
        const std::string lhs_name = to_lower_ascii(display_name_or_resref(lhs));
        const std::string rhs_name = to_lower_ascii(display_name_or_resref(rhs));
        if (lhs_name != rhs_name) {
            return lhs_name < rhs_name;
        }

        const std::string lhs_resref = to_lower_ascii(lhs.resref);
        const std::string rhs_resref = to_lower_ascii(rhs.resref);
        if (lhs_resref != rhs_resref) {
            return lhs_resref < rhs_resref;
        }

        if (lhs.name != rhs.name) {
            return lhs.name < rhs.name;
        }
        return lhs.resref < rhs.resref;
    });
    return areas;
}

bool ToolsetBackend::update_loaded_area_label(
    std::string_view resref, std::string_view label)
{
    const auto area = std::ranges::find(
        loaded_areas_, resref, &LoadedAreaEntry::resref);
    if (area == loaded_areas_.end() || area->name == label) {
        return false;
    }
    area->name = label;
    return true;
}

size_t ToolsetBackend::update_loaded_area_maps(
    std::span<const std::filesystem::path> paths)
{
    if (current_project_dir_.empty() || paths.empty()) { return 0; }

    size_t updated = 0;
    for (auto& area : loaded_areas_) {
        const auto expected = project_area_map_path(
            current_project_dir_, area.resref);
        if (std::ranges::find(paths, expected) == paths.end()) {
            continue;
        }
        std::error_code ec;
        if (!std::filesystem::is_regular_file(expected, ec)
            || area.map_path == expected) {
            continue;
        }
        area.map_path = expected;
        area.map_pending = false;
        ++updated;
    }
    return updated;
}

ProjectTreeResult ToolsetBackend::list_project_tree(std::string_view query) const
{
    if (server_workspace()) { return browser_project_tree(browser_session_, query); }
    if (current_project_dir_.empty()) {
        ProjectTreeResult result;
        result.message = "No project is open";
        return result;
    }
    return load_project_tree(current_project_dir_, query);
}

void ToolsetBackend::refresh_loaded_project_areas()
{
    if (current_project_dir_.empty()) { return; }
    const auto tree = load_project_tree(current_project_dir_);
    if (!tree.ok) { return; }
    loaded_areas_.clear();
    append_project_areas(tree.root, current_project_dir_, loaded_areas_);
    ++module_generation_;
}

ProjectModuleSummary ToolsetBackend::project_module_summary() const
{
    if (server_workspace()) { return {browser_session_.phase == BrowserPhase::ready, browser_session_.dependencies.haks, browser_session_.diagnostic}; }
    if (current_project_dir_.empty()) {
        ProjectModuleSummary result;
        result.message = "No project is open";
        return result;
    }
    return load_project_module_summary(current_project_dir_);
}

bool ToolsetBackend::has_command(std::string_view command_id) const
{
    return command_bus_.has_command(command_id);
}

std::filesystem::path ToolsetBackend::current_project_dir() const
{
    return current_project_dir_;
}

ObjectHandle ToolsetBackend::module_object() const noexcept
{
    const auto* objects = nw::kernel::services().get<nw::ObjectManager>();
    return objects && objects->valid(module_object_) ? module_object_ : ObjectHandle{};
}

uint64_t ToolsetBackend::module_generation() const noexcept
{
    return module_generation_;
}

CommandResult ToolsetBackend::open_area_document(std::string resource, std::string title,
    const CommandInvocation& invocation)
{
    // Both callers have validated the requested resource. One Area surface is
    // replaced synchronously; no second document or pending switch is retained.
    auto* current = workspace_->find_tab("area");
    const std::string decision = command_arg_string(invocation.args, 1);
    if (invocation.args.size() != 1) {
        if (invocation.args.size() != 3
            || (decision != "--save-current-area" && decision != "--discard-current-area")) {
            return command_result(CommandStatus::rejected,
                "Invalid area switch confirmation", CommandOutputChannel::warn);
        }
        if (!current || current->detail != command_arg_string(invocation.args, 2)) {
            return command_result(CommandStatus::rejected,
                "The current area changed; select the requested area again", CommandOutputChannel::warn);
        }
    }

    if (current && current->detail != resource && current->dirty) {
        if (decision.empty()) {
            auto result = command_result(CommandStatus::rejected,
                "Save changes before switching areas?", CommandOutputChannel::warn);
            CommandPrompt prompt;
            prompt.id = "workspace.switch_area.save";
            prompt.title = "Save changes?";
            prompt.message = "Save changes to " + current->title + " before opening " + title + "?";
            prompt.detail = current->detail;
            const auto requested = command_arg_string(invocation.args, 0);
            prompt.actions = {
                {"save", "Save", invocation.command_id, {requested, "--save-current-area", current->detail}},
                {"discard", "Discard", invocation.command_id, {requested, "--discard-current-area", current->detail}},
                {"cancel", "Cancel", {}, {}},
            };
            result.prompt = std::move(prompt);
            return result;
        }
        if (decision == "--save-current-area") {
            const std::array<std::string_view, 1> ids{"area"};
            auto saved = save_workspace_documents(
                *workspace_, current_project_dir_, ids, module_object_);
            if (!saved.ok()) { return saved; }
            workspace_->open_area_tab(std::move(resource), std::move(title));
            return saved;
        }
        current->dirty = false;
    }
    workspace_->open_area_tab(resource, std::move(title));
    return command_result(CommandStatus::success, "Opened area: " + resource);
}

CommandResult ToolsetBackend::open_module(std::string_view path)
{
    return open_recent_workspace({std::filesystem::path{path}.stem().string(), std::string{path}}, client_executable_, client_cache_root());
}

CommandResult ToolsetBackend::open_project(std::string_view path, kernel::ModuleLoadProgressSink)
{
    if (path.empty()) { return command_result(CommandStatus::rejected, "No project path provided", CommandOutputChannel::warn); }
    return open_recent_workspace({project_display_name(std::filesystem::path{path}), std::string{path}}, client_executable_, client_cache_root());
}

CommandResult ToolsetBackend::execute_command(std::string_view command_id, const std::vector<std::string_view>& args, CommandContext context)
{
    CommandArgs command_args;
    command_args.reserve(args.size());
    for (std::string_view arg : args) {
        command_args.push_back(CommandArg::positional_string(std::string(arg)));
    }
    return execute_command(CommandInvocation{std::string{command_id}, std::move(command_args)}, std::move(context));
}

CommandResult ToolsetBackend::execute_command(CommandInvocation invocation, CommandContext context)
{
    const ScopedClientEditPhase trace{ClientEditPhase::command};
    if (blueprint_operation_active() && !invocation.command_id.starts_with("blueprint.references.")) {
        return command_result(CommandStatus::rejected, "Finish the blueprint reference operation before editing", CommandOutputChannel::warn);
    }
    if (std::any_of(blueprint_write_results_.begin(), blueprint_write_results_.end(),
            [](const auto& row) { return row.saved && !row.published; })
        && invocation.command_id != "blueprint.refresh") {
        return commit_blueprint_writes();
    }
    return command_bus_.execute(std::move(invocation), context_with_backend_defaults(std::move(context), workspace_));
}

CommandResult ToolsetBackend::place_area_objects(
    ObjectHandle area,
    std::span<const ObjectHandle> objects,
    CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::place_area_objects(
        area, objects, "Place area object", context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::transform_area_object(
    ObjectTransformEdit edit, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected,
            "Finish the blueprint operation before editing",
            CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = commit_object_transform_edit(
        std::move(edit), "Move object", context);
    if (result.ok() && result.undo_action && context.record_undo
        && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::edit_area_tiles(
    AreaTileEditBatch edit,
    std::string label,
    CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected,
            "Finish the blueprint operation before editing",
            CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = commit_area_tile_edits(
        std::move(edit), std::move(label), context);
    if (result.ok() && result.undo_action && context.record_undo
        && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::erase_area_tiles(
    AreaTileEraseEditBatch edit, std::string label, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected,
            "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    auto result = commit_area_tile_erase_edits(std::move(edit), std::move(label), context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::edit_creature_inventory(CreatureInventoryEditBatch edit, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    auto result = commit_creature_inventory_edits(std::move(edit), "Move Creature item", context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::place_creature_items(
    ObjectHandle creature,
    std::span<const ItemPlacement> placements,
    CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::place_creature_items(
        creature, placements, "Place Creature item", context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::place_items(
    ObjectHandle owner,
    std::span<const ItemPlacement> placements,
    CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::place_items(
        owner, placements, "Place item", context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::place_store_items(
    ObjectHandle store,
    std::span<const StoreItemPlacement> placements,
    CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::place_store_items(
        store, placements, "Place Store item", context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::replace_encounter_spawns(
    EncounterSpawnEdit edit, std::string label, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::commit_encounter_spawn_edit(
        std::move(edit), std::move(label), context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::replace_sound_resources(
    SoundResourceEdit edit, std::string label, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = nw::toolset::commit_sound_resource_edit(
        std::move(edit), std::move(label), context);
    if (result.ok() && result.undo_action && context.record_undo && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::resize_sound_radius(
    SoundRadiusEdit edit, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected,
            "Finish the blueprint operation before editing",
            CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(std::move(context), workspace_);
    CommandResult result = commit_sound_radius_edit(
        std::move(edit), "Resize Sound radius", context);
    if (result.ok() && result.undo_action && context.record_undo
        && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

CommandResult ToolsetBackend::replace_encounter_spawn_points(
    EncounterSpawnPointBatchEdit edit, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected,
            "Finish the blueprint operation before editing",
            CommandOutputChannel::warn);
    }
    context = context_with_backend_defaults(
        std::move(context), workspace_);
    CommandResult result = commit_encounter_spawn_point_edit(
        std::move(edit), "Edit Encounter spawn points", context);
    if (result.ok() && result.undo_action && context.record_undo
        && context.workspace) {
        context.workspace->push_undo(*result.undo_action);
    }
    return result;
}

TerminalCompletionResult ToolsetBackend::complete_console_command(std::string_view line, size_t cursor_byte_position) const
{
    return terminal_.complete(command_bus_, line, cursor_byte_position);
}

bool ToolsetBackend::is_open_module_dialog_invocation(std::string_view line) const
{
    const TerminalParseResult parsed = terminal_.parse(line);
    if (!parsed.error.empty() || parsed.empty || !parsed.invocation.args.empty()) {
        return false;
    }
    return command_bus_.resolve_id(parsed.invocation.command_id) == "toolset.open";
}

bool ToolsetBackend::is_open_project_dialog_invocation(std::string_view line) const
{
    const TerminalParseResult parsed = terminal_.parse(line);
    if (!parsed.error.empty() || parsed.empty || !parsed.invocation.args.empty()) {
        return false;
    }
    return command_bus_.resolve_id(parsed.invocation.command_id) == "toolset.open_project";
}

CommandResult ToolsetBackend::console_execute(std::string_view line, CommandContext context)
{
    if (blueprint_operation_active() || blueprint_publication_pending()) {
        return command_result(CommandStatus::rejected, "Finish the blueprint operation before editing", CommandOutputChannel::warn);
    }
    return terminal_.execute(command_bus_, line, context_with_backend_defaults(std::move(context), workspace_));
}

CommandResult ToolsetBackend::live_console_execute(std::string_view line)
{
    // Only local preview commands may cross from live play into the editor command bus.
    auto parsed = terminal_.parse(line);
    if (!parsed.error.empty()) {
        return command_result(CommandStatus::rejected, std::move(parsed.error), CommandOutputChannel::warn);
    }
    if (parsed.invocation.command_id != "area.weather") {
        return command_result(CommandStatus::unknown_command,
            std::string{"Unknown live command: "} + std::string{line}, CommandOutputChannel::warn);
    }
    return command_bus_.execute(std::move(parsed.invocation),
        CommandContext{.source = CommandSource::terminal, .record_undo = false});
}

void ToolsetBackend::register_native_command(CommandSpec spec, CommandBus::Handler handler)
{
    std::string error;
    if (!command_bus_.register_command(std::move(spec), std::move(handler), &error) && shell_) {
        shell_->append_output("warn", error);
    }
}

void ToolsetBackend::register_hidden_editor_command(std::string id, CommandFlags effects, CommandBus::Handler handler)
{
    CommandSpec spec;
    spec.id = std::move(id);
    spec.title = spec.id;
    spec.category = "editor";
    spec.scope = CommandScope::global;
    spec.flags = CommandFlags::hidden | effects;
    register_native_command(std::move(spec), std::move(handler));
}

void ToolsetBackend::register_native_commands()
{
    if (command_bus_.has_command("command.undo")) { return; }
    register_browser_commands();
    register_area_commands();
    register_blueprint_commands();
    register_editor_commands();
    register_shell_commands();
    register_property_commands();
    register_object_commands();
    register_native_command(CommandSpec{
                                "toolset.module_properties",
                                "Module Properties",
                                "Open module properties",
                                "module",
                                {"props"},
                                CommandScope::global,
                                CommandFlags::none,
                                {},
                                "toolset.module_properties",
                            },
        [this](const CommandInvocation&, CommandContext&) {
            if (!bridge_ || !workspace_) {
                return command_result(CommandStatus::failed,
                    "Workspace unavailable", CommandOutputChannel::error);
            }

            if (server_workspace()) {
                if (browser_session_.phase != BrowserPhase::ready) {
                    return command_result(CommandStatus::rejected,
                        "Server module is not ready", CommandOutputChannel::warn);
                }
                workspace_->ensure_default_tabs(server_target_.name);
                bridge_->clear_active_object();
                bridge_->clear_active_area();
                if (shell_) { shell_->set_module_properties_visible(true); }
                return command_result(CommandStatus::success,
                    "Opened Module Details", CommandOutputChannel::none);
            }

            const ObjectHandle object = module_object();
            const auto* module = nw::kernel::objects().get<nw::Module>(object);
            if (!module) {
                return command_result(CommandStatus::rejected,
                    "No module is open", CommandOutputChannel::warn);
            }

            std::string title = nw::kernel::strings().get(module->name);
            if (is_blank_ascii(title)) {
                title = current_project_dir_.empty()
                    ? std::string{"Module"}
                    : project_display_name(current_project_dir_);
            }
            workspace_->ensure_default_tabs(std::move(title));
            bridge_->publish_active_object(object);
            if (shell_) { shell_->set_module_properties_visible(true); }
            return command_result(CommandStatus::success,
                "Opened Module Details", CommandOutputChannel::none);
        });
}

} // namespace nw::toolset

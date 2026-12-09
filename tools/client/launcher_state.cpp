#include "launcher_state.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <filesystem>
#include <utility>

namespace nw::toolset {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string_view trim_ascii(std::string_view text) noexcept
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) {
        text.remove_suffix(1);
    }
    return text;
}

[[nodiscard]] bool looks_like_ipv4(std::string_view host) noexcept
{
    if (host.empty()) {
        return false;
    }
    std::string_view rem = host;
    for (int octet = 0; octet < 4; ++octet) {
        const size_t dot = rem.find('.');
        if ((octet < 3 && dot == std::string_view::npos)
            || (octet == 3 && dot != std::string_view::npos)) {
            return false;
        }
        const std::string_view part = (dot == std::string_view::npos) ? rem : rem.substr(0, dot);
        if (part.empty() || part.size() > 3) {
            return false;
        }
        uint32_t value = 0;
        const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), value);
        if (ec != std::errc{} || end != part.data() + part.size() || value > 255u) {
            return false;
        }
        if (dot != std::string_view::npos) {
            rem.remove_prefix(dot + 1);
        }
    }
    return true;
}

[[nodiscard]] bool has_mod_extension(const fs::path& path)
{
    std::string ext = path.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext == ".mod";
}

[[nodiscard]] bool ascii_iless(std::string_view a, std::string_view b) noexcept
{
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const unsigned char ca = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(a[i])));
        const unsigned char cb = static_cast<unsigned char>(std::tolower(static_cast<unsigned char>(b[i])));
        if (ca != cb) {
            return ca < cb;
        }
    }
    return a.size() < b.size();
}

[[nodiscard]] std::string escape_rml(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(ch);
            break;
        }
    }
    return out;
}

} // namespace

std::vector<LauncherModuleEntry> discover_installed_modules(const fs::path& modules_dir)
{
    std::vector<LauncherModuleEntry> modules;
    if (modules_dir.empty()) {
        return modules;
    }
    std::error_code ec;
    if (!fs::is_directory(modules_dir, ec) || ec) {
        return modules;
    }

    fs::directory_iterator it(modules_dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        return modules;
    }
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) {
            break;
        }
        std::error_code entry_ec;
        if (!it->is_regular_file(entry_ec) || entry_ec) {
            continue;
        }
        const fs::path p = it->path();
        if (!has_mod_extension(p)) {
            continue;
        }
        const fs::path abs = fs::absolute(p, entry_ec).lexically_normal();
        const fs::path normalized = entry_ec ? p.lexically_normal() : abs;
        modules.push_back(LauncherModuleEntry{
            .name = normalized.stem().string(),
            .path = normalized.string(),
        });
        if (modules.size() >= kMaxLauncherInstalledModules) {
            break;
        }
    }

    std::ranges::sort(modules, [](const LauncherModuleEntry& a, const LauncherModuleEntry& b) {
        if (ascii_iless(a.name, b.name)) {
            return true;
        }
        if (ascii_iless(b.name, a.name)) {
            return false;
        }
        return a.path < b.path;
    });
    return modules;
}

bool resolve_launcher_targets(std::span<const std::string_view> raw_targets,
    std::span<LauncherTargetResolution> out_results)
{
    if (raw_targets.size() != out_results.size()) {
        for (auto& out : out_results) {
            out = {};
        }
        return false;
    }

    for (size_t i = 0; i < raw_targets.size(); ++i) {
        auto& out = out_results[i];
        out = {};

        const std::string_view trimmed = trim_ascii(raw_targets[i]);
        if (trimmed.empty()) {
            out.error = "Select a module (.mod), project folder, or server address (host:port).";
            continue;
        }
        if (trimmed.find('\0') != std::string_view::npos) {
            out.error = "Target contains invalid null characters.";
            continue;
        }

        const size_t colon = trimmed.rfind(':');
        if (colon != std::string_view::npos && colon > 0 && colon + 1 < trimmed.size()) {
            const std::string_view host = trimmed.substr(0, colon);
            const std::string_view port_text = trimmed.substr(colon + 1);
            if (host == "localhost" || looks_like_ipv4(host)) {
                uint16_t port = 0;
                const auto [end, ec] = std::from_chars(
                    port_text.data(), port_text.data() + port_text.size(), port);
                if (ec == std::errc{} && end == port_text.data() + port_text.size() && port > 0) {
                    out.kind = LauncherTargetKind::endpoint;
                    out.normalized_target = std::string{trimmed};
                    out.display_name = out.normalized_target;
                } else {
                    out.error = "Invalid server port in '" + std::string{trimmed} + "'. Expected 1-65535.";
                }
                continue;
            }
        }

        std::error_code ec;
        const fs::path raw_path{trimmed};
        const fs::file_status st = fs::status(raw_path, ec);
        if (st.type() == fs::file_type::not_found) {
            out.error = "Path not found: " + std::string{trimmed};
            continue;
        }
        if (ec) {
            out.error = "Cannot access path: " + ec.message();
            continue;
        }

        const fs::path abs_path = fs::absolute(raw_path, ec).lexically_normal();
        const fs::path resolved_path = ec ? raw_path.lexically_normal() : abs_path;

        if (fs::is_regular_file(st)) {
            if (!has_mod_extension(resolved_path)) {
                out.error = "Unsupported file '" + resolved_path.filename().string()
                    + "'. Choose a .mod module file, project folder, or host:port.";
                continue;
            }
            out.kind = LauncherTargetKind::module_file;
            out.normalized_target = resolved_path.string();
            out.display_name = resolved_path.stem().string();
            continue;
        }

        if (fs::is_directory(st)) {
            bool valid_project = false;
            try {
                valid_project = is_project_directory(resolved_path);
            } catch (const std::exception&) {
                valid_project = false;
            }
            if (!valid_project) {
                out.error = "Folder is not a rollnw project (missing rollnw.json): " + resolved_path.string();
                continue;
            }
            out.kind = LauncherTargetKind::project_dir;
            out.normalized_target = resolved_path.string();
            out.display_name = project_display_name(resolved_path);
            continue;
        }

        out.error = "Unsupported target path: " + resolved_path.string();
    }

    return true;
}

LauncherTargetResolution resolve_launcher_target(std::string_view raw_target)
{
    LauncherTargetResolution result{};
    (void)resolve_launcher_targets(std::span{&raw_target, 1}, std::span{&result, 1});
    return result;
}

void select_launcher_pane(LauncherState& state, LauncherPane pane) noexcept
{
    if (state.active_pane == pane && !state.module_dropdown_open) {
        return;
    }
    state.active_pane = pane;
    state.module_dropdown_open = false;
    state.status_message.clear();
    state.status_is_error = false;
    ++state.revision;
}

void select_launcher_source(LauncherState& state, LauncherSessionSource source) noexcept
{
    if (state.session_source == source && !state.module_dropdown_open) {
        return;
    }
    state.session_source = source;
    state.module_dropdown_open = false;
    state.status_message.clear();
    state.status_is_error = false;
    ++state.revision;
}

void set_launcher_installed_modules(LauncherState& state, std::vector<LauncherModuleEntry> modules)
{
    if (state.installed_modules == modules) {
        return;
    }
    state.installed_modules = std::move(modules);
    ++state.revision;
}

void set_launcher_target(LauncherState& state, std::string target)
{
    std::string& slot = (state.active_pane == LauncherPane::direct) ? state.direct_target
        : (state.active_pane == LauncherPane::build)                ? state.build_target
                                                                    : state.play_target;
    const bool dropdown_was_open = state.module_dropdown_open;
    state.module_dropdown_open = false;
    if (slot == target && !dropdown_was_open) {
        return;
    }
    slot = std::move(target);
    if (state.status_is_error) {
        state.status_message.clear();
        state.status_is_error = false;
    }
    ++state.revision;
}

void set_launcher_server_target(LauncherState& state, std::string target)
{
    if (state.server_target == target) {
        return;
    }
    state.server_target = std::move(target);
    if (state.status_is_error) {
        state.status_message.clear();
        state.status_is_error = false;
    }
    ++state.revision;
}

void set_launcher_module_dropdown_open(LauncherState& state, bool open) noexcept
{
    if (state.module_dropdown_open == open) {
        return;
    }
    state.module_dropdown_open = open;
    ++state.revision;
}

void set_launcher_status(LauncherState& state, std::string message, bool is_error)
{
    if (state.status_message == message && state.status_is_error == is_error) {
        return;
    }
    state.status_message = std::move(message);
    state.status_is_error = is_error;
    ++state.revision;
}

void clear_launcher_status(LauncherState& state) noexcept
{
    if (state.status_message.empty() && !state.status_is_error) {
        return;
    }
    state.status_message.clear();
    state.status_is_error = false;
    ++state.revision;
}

void open_launcher_import_modal(LauncherState& state)
{
    state.module_dropdown_open = false;
    state.import_modal.open = true;
    if (state.import_modal.source_path.empty() && !state.build_target.empty()
        && has_mod_extension(fs::path{state.build_target})) {
        state.import_modal.source_path = state.build_target;
    }
    if (!state.import_modal.importing) {
        state.import_modal.status_message.clear();
        state.import_modal.status_is_error = false;
    }
    ++state.revision;
}

void close_launcher_import_modal(LauncherState& state) noexcept
{
    if (!state.import_modal.open || state.import_modal.importing) {
        return;
    }
    state.import_modal.open = false;
    state.import_modal.status_message.clear();
    state.import_modal.status_is_error = false;
    ++state.revision;
}

void set_launcher_import_source(LauncherState& state, std::string path)
{
    if (state.import_modal.source_path == path && !state.import_modal.status_is_error) {
        return;
    }
    state.import_modal.source_path = std::move(path);
    if (state.import_modal.status_is_error) {
        state.import_modal.status_message.clear();
        state.import_modal.status_is_error = false;
    }
    ++state.revision;
}

void set_launcher_import_destination(LauncherState& state, std::string parent_dir)
{
    if (state.import_modal.destination_parent == parent_dir && !state.import_modal.status_is_error) {
        return;
    }
    state.import_modal.destination_parent = std::move(parent_dir);
    if (state.import_modal.status_is_error) {
        state.import_modal.status_message.clear();
        state.import_modal.status_is_error = false;
    }
    ++state.revision;
}

void set_launcher_import_status(LauncherState& state, std::string message, bool is_error, bool importing)
{
    if (state.import_modal.status_message == message
        && state.import_modal.status_is_error == is_error
        && state.import_modal.importing == importing) {
        return;
    }
    state.import_modal.status_message = std::move(message);
    state.import_modal.status_is_error = is_error;
    state.import_modal.importing = importing;
    ++state.revision;
}

std::string launcher_import_destination_preview(const LauncherImportModalState& modal)
{
    if (modal.destination_parent.empty()) {
        return {};
    }
    if (modal.source_path.empty()) {
        return modal.destination_parent;
    }
    return (fs::path{modal.destination_parent} / fs::path{modal.source_path}.stem()).string();
}

std::string_view active_launcher_target(const LauncherState& state) noexcept
{
    switch (state.active_pane) {
    case LauncherPane::direct:
        return state.direct_target;
    case LauncherPane::build:
        return state.build_target;
    case LauncherPane::play:
        return state.play_target;
    }
    return {};
}

std::string launcher_selected_module_label(const LauncherState& state)
{
    const std::string_view current = active_launcher_target(state);
    if (current.empty()) {
        return state.installed_modules.empty()
            ? "No modules found — browse for a .mod or project"
            : "Select a module...";
    }
    for (const auto& mod : state.installed_modules) {
        if (mod.path == current) {
            return mod.name;
        }
    }
    const fs::path p{current};
    std::error_code ec;
    if (fs::is_directory(p, ec) && !ec) {
        return project_display_name(p);
    }
    if (has_mod_extension(p)) {
        return p.stem().string();
    }
    return std::string{current};
}

std::string_view launcher_pane_title(LauncherPane pane, LauncherSessionSource source) noexcept
{
    switch (pane) {
    case LauncherPane::play:
        return (source == LauncherSessionSource::server) ? "Join a Server" : "Play Local Module";
    case LauncherPane::build:
        return "Open in Toolset";
    case LauncherPane::direct:
        return (source == LauncherSessionSource::server) ? "Direct on a Server" : "Direct Local Module";
    }
    return {};
}

std::string_view launcher_pane_cta(LauncherPane pane, LauncherSessionSource source) noexcept
{
    switch (pane) {
    case LauncherPane::play:
        return (source == LauncherSessionSource::server) ? "Connect" : "Play";
    case LauncherPane::build:
        return "Build";
    case LauncherPane::direct:
        return (source == LauncherSessionSource::server) ? "Connect as DM" : "Direct";
    }
    return {};
}

std::string_view launcher_recent_heading(LauncherPane pane, LauncherSessionSource source) noexcept
{
    if (pane == LauncherPane::build) {
        return "Recent Projects";
    }
    return (source == LauncherSessionSource::server) ? "Recent Servers" : "Recent Modules";
}

void seed_launcher_default_targets(LauncherState& state, std::span<const RecentProjectEntry> recents)
{
    std::string preferred_module;
    for (const auto& entry : recents) {
        if (entry.path.empty() || !entry.error.empty()) {
            continue;
        }
        if (entry.kind == RecentProjectKind::project && preferred_module.empty()) {
            preferred_module = entry.path;
        } else if (entry.kind == RecentProjectKind::server && state.server_target.empty()) {
            state.server_target = entry.path;
            ++state.revision;
        }
    }
    if (preferred_module.empty() && !state.installed_modules.empty()) {
        preferred_module = state.installed_modules.front().path;
    }
    if (!preferred_module.empty()) {
        bool changed = false;
        if (state.play_target.empty()) {
            state.play_target = preferred_module;
            changed = true;
        }
        if (state.build_target.empty()) {
            state.build_target = preferred_module;
            changed = true;
        }
        if (state.direct_target.empty()) {
            state.direct_target = preferred_module;
            changed = true;
        }
        if (changed) {
            ++state.revision;
        }
    }
}

std::string build_launcher_module_menu_markup(const LauncherState& state)
{
    if (state.installed_modules.empty()) {
        return "<div class=\"launcher_select_empty\">No .mod files found in your NWN modules folder.</div>";
    }
    const std::string_view current = active_launcher_target(state);
    std::string markup;
    markup.reserve(state.installed_modules.size() * 140u);
    for (size_t i = 0; i < state.installed_modules.size(); ++i) {
        const auto& mod = state.installed_modules[i];
        const bool selected = (mod.path == current);
        markup += "<div class=\"launcher_select_option";
        if (selected) {
            markup += " selected";
        }
        markup += "\" data-key=\"" + std::to_string(i) + "\"><span class=\"launcher_select_option_name\">";
        markup += escape_rml(mod.name);
        markup += "</span><span class=\"launcher_select_option_ext\">.mod</span></div>";
    }
    return markup;
}

std::string build_launcher_recent_markup(
    std::span<const RecentProjectEntry> recents, LauncherPane pane, LauncherSessionSource source)
{
    const bool want_servers = (pane != LauncherPane::build && source == LauncherSessionSource::server);
    const std::string_view action_label = (pane == LauncherPane::build) ? "Build"
        : want_servers                                                  ? "Connect"
        : (pane == LauncherPane::direct)                                ? "Direct"
                                                                        : "Play";

    std::string markup;
    markup.reserve(recents.size() * 256u);
    size_t matched = 0;
    for (size_t i = 0; i < recents.size(); ++i) {
        const auto& entry = recents[i];
        const bool is_server = (entry.kind == RecentProjectKind::server);
        if (is_server != want_servers) {
            continue;
        }
        ++matched;
        const std::string index = std::to_string(i);
        const bool unavailable = !entry.error.empty();
        const std::string_view badge = is_server
            ? "SERVER"
            : (has_mod_extension(fs::path{entry.path}) ? "MODULE" : "PROJECT");

        markup += "<div class=\"launcher_recent_row\"><div class=\"launcher_recent_item";
        if (unavailable) {
            markup += " unavailable";
        }
        markup += "\" data-key=\"" + index + "\"><div class=\"launcher_recent_main\">"
                                             "<div class=\"launcher_recent_header\"><span class=\"launcher_recent_name\">";
        markup += escape_rml(entry.name.empty() ? entry.path : entry.name);
        markup += "</span><span class=\"launcher_recent_badge\">";
        markup += badge;
        markup += "</span></div><div class=\"launcher_recent_path\">";
        markup += escape_rml(entry.path);
        markup += "</div>";
        if (unavailable) {
            markup += "<div class=\"launcher_recent_error\">";
            markup += escape_rml(entry.error);
            markup += "</div>";
        }
        markup += "</div><div class=\"launcher_recent_cta\">";
        markup += action_label;
        markup += "</div></div><button class=\"launcher_recent_remove\" type=\"button\" data-key=\""
            + index + "\" title=\"Remove from recent\">&#xd7;</button></div>";
    }

    if (matched == 0) {
        if (pane == LauncherPane::build) {
            return "<div class=\"launcher_empty\">No recent projects yet.</div>";
        }
        if (want_servers) {
            return "<div class=\"launcher_empty\">No recent servers yet.</div>";
        }
        return "<div class=\"launcher_empty\">No recent modules or projects yet.</div>";
    }
    return markup;
}

} // namespace nw::toolset

#include "../tools/client/browser_connection.hpp"
#include "../tools/client/dialog_document.hpp"
#include "../tools/client/object_document.hpp"
#ifdef ROLLNW_BROWSER_PROBE_AREA_ASSETS
#include "../tools/client/nwn_area_assets.hpp"
#endif
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Placeable.hpp>

#include <nlohmann/json.hpp>
#include <nowide/args.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/util/error_context.hpp>
#include <nw/util/platform.hpp>
#include <openssl/sha.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

using namespace nw;
using namespace nw::toolset;

namespace {
std::string digest(std::string_view bytes)
{
    unsigned char value[SHA256_DIGEST_LENGTH];
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), value);
    std::string hex;
    constexpr auto digits = "0123456789abcdef";
    for (unsigned char ch : value) {
        hex += digits[ch >> 4];
        hex += digits[ch & 15];
    }
    return hex;
}
} // namespace

int main(int argc, char** argv)
{
    nowide::args arguments(argc, argv);
    if (argc < 7) { return 2; }
    init_logger(argc, argv);
    BrowserSession session;
    BrowserConnection connection;
    nlohmann::json report;
    int result = 1;
    try {
        kernel::config().set_paths(path_from_string(argv[3]), path_from_string(argv[4]));
        ConfigOptions options;
        options.profile = "nwn1";
        options.stdlib_path = path_from_string(argv[5]);
        kernel::config().initialize(std::move(options));
        kernel::services().start();
        std::string error;
        size_t consumed = 0;
        const auto port = std::stoi(argv[1], &consumed);
        require_with_context(consumed == std::string_view{argv[1]}.size() && port > 0 && port <= UINT16_MAX, "Invalid probe port");
        if (!start_browser_session(session, path_from_string(argv[2]), error)
            || !connect_browser(connection, session, static_cast<uint16_t>(port), {}, error)) { throw std::runtime_error(error); }
        auto wait = [&](auto done) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (!done()) {
                if (!pump_browser_connection(connection, session)) { throw std::runtime_error(error_with_context(session.diagnostic)); }
                require_with_context(std::chrono::steady_clock::now() < deadline, "Probe phase exceeded 60 seconds");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        };
        wait([&] { return session.phase == BrowserPhase::finalize; });
        report["catalog_count"] = session.catalog.size();
        report["haks"] = session.dependencies.haks.size();
        report["tlk"] = session.dependencies.tlk;
        report["directory"] = std::string{path_to_string(session.directory)};
        report["world"] = session.dependencies.world;
        report["startup_bytes"] = 0;
        for (const auto& row : session.catalog) {
            if (row.startup) {
                report["startup_bytes"] = report["startup_bytes"].get<uint64_t>() + row.size;
            } else if (session.complete[row.id - 1]) {
                throw std::runtime_error("Document fetched automatically");
            }
        }
        ObjectHandle module;
        if (!mount_browser_resources(session, module, error)) { throw std::runtime_error(error); }
        report["module_name"] = live_object_display_name(module);
        report["tree_count"] = browser_project_tree(session, {}).node_count;
        report["resources"] = nlohmann::json::array();
        report["areas"] = nlohmann::json::array();
        for (int arg = 7; arg < argc; ++arg) {
            const bool area = std::string_view{argv[arg]} == "--area";
            if (area) { require_with_context(++arg < argc, "--area requires a catalog path"); }
            const std::string path{argv[arg]};
            ERRARE("[browser/probe] catalog path='{}' area={}", std::string_view{path}, area);
            const auto row = std::ranges::find_if(session.catalog, [&](const auto& r) { return r.path == path; });
            if (row == session.catalog.end()) { throw std::runtime_error("Requested probe resource not in catalog: " + path); }
            if (area) {
#ifdef ROLLNW_BROWSER_PROBE_AREA_ASSETS
                using Clock = std::chrono::steady_clock;
                const auto now = [] { return server::detail::network_time_ms(); };
                const auto elapsed = [](auto start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
                auto& views = connection.views;
                if (!views.world && !enable_browser_views(session, views, now(), error)) { throw std::runtime_error(error_with_context(error)); }
                wait([&] { return views.discovered; });
                const auto objects = kernel::objects().object_count();
                const auto received = session.received;
                const auto start = Clock::now();
                uint64_t request = 0;
                if (!open_browser_area(session, views, row->id, true, now(), request, error)) { throw std::runtime_error(error_with_context(error)); }
                const auto found = std::ranges::find(views.rows, request, &BrowserView::request);
                require_with_context(found != views.rows.end(), "Opened Area request has no interest row");
                auto& interest = *found;
                wait([&] {
                    require_with_context(interest.request == request && interest.phase != BrowserViewPhase::invalid,
                        "Area request rejected: " + views.diagnostic);
                    return interest.phase == BrowserViewPhase::ready;
                });
                const auto receipt_ms = elapsed(start);
                const auto& snapshot = std::get<server::AreaViewSnapshot>(interest.snapshot);
                NwnAreaAssets assets;
                const auto acquisition_start = Clock::now();
                if (!begin_nwn_area_assets(session, kernel::resman(), {&snapshot, 1}, ObjectVisualRenderMode::toolset, assets, error)) { throw std::runtime_error(error_with_context(error)); }
                size_t steps = 0;
                double longest_ms = 0;
                wait([&] {
                    const auto step = Clock::now();
                    const auto phase = advance_nwn_area_assets(session, kernel::resman(), assets);
                    longest_ms = std::max(longest_ms, elapsed(step));
                    ++steps;
                    require_with_context(phase != NwnTileAssetPhase::failed, assets.tiles.diagnostic);
                    return phase == NwnTileAssetPhase::ready;
                });
                nlohmann::json area_report{{"path", path}, {"area_handle", snapshot.view.area.to_ull()},
                    {"tiles", snapshot.view.tiles.size()}, {"placed_objects", snapshot.view.objects.size()},
                    {"model_rows", snapshot.view.models.size()}, {"snapshot_encoded_bytes", interest.receiver.total},
                    {"receipt_ms", receipt_ms}, {"acquisition_ms", elapsed(acquisition_start)},
                    {"advance_steps", steps}, {"longest_advance_ms", longest_ms},
                    {"models", assets.tiles.model_assets.models.size()},
                    {"unavailable_model_rows", assets.areas[0].unavailable_models.size()},
                    {"unavailable_helpers", std::ranges::count(assets.areas[0].helper_available, uint8_t{0})},
                    {"assets", nlohmann::json::array()}, {"downloaded_bytes", 0}};
                // Evidence-only reread of selected keys. Never scan a project or
                // infer browser rows from the partial session cache.
                std::vector<Resource> keys;
                for (const auto& name : assets.tiles.tilesets) {
                    keys.emplace_back(name, ResourceType::set);
                }
                for (const auto& asset : assets.tiles.model_assets.assets) {
                    if (asset.read) { keys.emplace_back(asset.name, asset.type); }
                }
                std::vector<uint32_t> module_ids;
                for (size_t first = 0; first < keys.size(); first += browser_asset_batch_limit) {
                    const auto batch = std::span{keys}.subspan(first, std::min(browser_asset_batch_limit, keys.size() - first));
                    std::vector<BrowserAssetLocation> locations(batch.size());
                    std::vector<ResourceData> bytes(batch.size());
                    if (!locate_browser_assets(session, kernel::resman(), assets.tiles.model_assets.index, batch, locations, error)
                        || !read_browser_assets(session, kernel::resman(), assets.tiles.model_assets.index, batch, bytes, error)) { throw std::runtime_error(error_with_context(error)); }
                    for (size_t i = 0; i < batch.size(); ++i) {
                        if (locations[i].catalog) { module_ids.push_back(locations[i].catalog); }
                        area_report["assets"].push_back({{"name", std::string{batch[i].resref.view()}}, {"type", static_cast<uint32_t>(batch[i].type)},
                            {"source", locations[i].catalog ? "module" : "installed"}, {"catalog", locations[i].catalog},
                            {"bytes", bytes[i].bytes.size()}, {"sha256", digest(bytes[i].bytes.string_view())}});
                    }
                }
                std::ranges::sort(module_ids);
                for (size_t i = 0; i < session.catalog.size(); ++i) {
                    const auto& resource = session.catalog[i];
                    require_with_context((resource.type != ResourceType::caf && resource.type != ResourceType::are && resource.type != ResourceType::git && resource.type != ResourceType::gic)
                            || (!session.complete[i] && session.received[i] == 0 && !std::filesystem::exists(session.resources_path / path_from_string(resource.path))),
                        "Area document unexpectedly acquired: " + resource.path);
                    const auto bytes = session.received[i] - received[i];
                    if (bytes) {
                        require_with_context(std::ranges::binary_search(module_ids, resource.id), "Downloaded resource was not a selected module winner: " + resource.path);
                        area_report["downloaded_bytes"] = area_report["downloaded_bytes"].get<uint64_t>() + bytes;
                    }
                }
                if (!publish_nwn_area_assets(session, kernel::resman(), assets, error)) { throw std::runtime_error(error_with_context(error)); }
                for (size_t i = 0; i < keys.size(); ++i) {
                    const auto published = kernel::resman().demand(keys[i]);
                    require_with_context(digest(published.bytes.string_view()) == area_report["assets"][i]["sha256"].get<std::string>(),
                        "Published asset bytes differ from the acquired winner: " + keys[i].filename());
                }
                require_with_context(kernel::objects().object_count() == objects, "Area preparation created local object replicas");
                area_report["published_bytes_match"] = true;
                area_report["authored_area_bytes"] = 0;
                area_report["local_object_count_unchanged"] = true;
                report["areas"].push_back(std::move(area_report));
                keys.clear();
                assets = {};
                // This probe installs no scene, so it sends close, never applied.
                if (!close_browser_views(views, {&request, 1}, now(), error)) { throw std::runtime_error(error_with_context(error)); }
                wait([&] { return interest.phase == BrowserViewPhase::empty; });
#else
                throw std::runtime_error("This probe build has no CPU Area asset adapter");
#endif
                continue;
            }
            const std::array ids{row->id};
            if (!request_browser_resources(session, ids)) { throw std::runtime_error("Probe request rejected"); }
            wait([&] {
                const auto ready = prepare_browser_resources(session, ids, error);
                if (!error.empty()) { throw std::runtime_error(error); }
                return ready;
            });
            std::ifstream input{session.resources_path / path, std::ios::binary};
            std::string bytes{std::istreambuf_iterator<char>{input}, {}};
            const auto hex = digest(bytes);
            if (!publish_browser_resources(session, kernel::resman(), error)) { throw std::runtime_error(error); }
            nlohmann::json resource{{"path", path}, {"bytes", bytes.size()}, {"sha256", hex}};
            ObjectBase* object = nullptr;
            if (row->type == ResourceType::caf) {
                object = kernel::objects().make_area(Resource::from_path(path).resref);
            } else if (row->type == ResourceType::utc) {
                object = kernel::objects().load_file<Creature>(session.resources_path / path);
            } else if (row->type == ResourceType::uti) {
                object = kernel::objects().load_file<Item>(session.resources_path / path);
            } else if (row->type == ResourceType::utp) {
                object = kernel::objects().load_file<Placeable>(session.resources_path / path);
            } else if (row->type == ResourceType::dlg) {
                DialogDocumentSnapshot dialog;
                load_dialog_document(session.resources_path / path, dialog);
                if (dialog.status != DialogDocumentStatus::ready) { throw std::runtime_error(dialog.diagnostic); }
                resource["dialog_rows"] = dialog.rows.size();
            }
            if (row->type == ResourceType::caf || row->type == ResourceType::utc || row->type == ResourceType::uti || row->type == ResourceType::utp) {
                if (!object) { throw std::runtime_error("Existing loader failed: " + path); }
                resource["display_name"] = live_object_display_name(object->handle());
                kernel::objects().destroy(object->handle());
            }
            report["resources"].push_back(std::move(resource));
        }
        result = 0;
        report["ok"] = true;
    } catch (const std::exception& ex) {
        report["ok"] = false;
        report["error"] = ex.what();
    }
    close_browser_connection(connection);
    kernel::services().shutdown();
    close_browser_session(session);
    std::ofstream output{path_from_string(argv[6])};
    output << report.dump(2);
    output.close();
    if (!output) { return 1; }
    return result;
}

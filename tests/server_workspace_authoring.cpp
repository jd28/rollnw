#include "../tools/client/browser_connection.hpp"
#include "test_kernel_restore.hpp"
#ifdef ROLLNW_TEST_CLIENT_SCENES
#include "../tools/client/browser_membership_assets.hpp"
#endif

#include <chrono>
#include <fstream>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/kernel/TilesetRegistry.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/Store.hpp>
#include <nw/resources/ResourceManager.hpp>
#include <nw/resources/StaticDirectory.hpp>
#include <nw/server/transport_gns.hpp>
#include <nw/server/workspace_authoring.hpp>
#include <nw/server/workspace_files.hpp>
#include <nw/server/workspace_insertions.hpp>
#include <nw/server/workspace_lifecycle.hpp>
#include <nw/server/workspace_memberships.hpp>
#include <nw/server/workspace_recovery.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/platform.hpp>
#include <nw/util/scope_exit.hpp>
#include <sqlite3.h>
#include <thread>
namespace {
using namespace nw;
using namespace nw::server;
namespace fs = std::filesystem;
constexpr auto combat = R"(
import core.effects as E;
[[value_type]] type Attack {
    attack_type: int; attack_result: int; attack_roll: int; attack_bonus: int;
    armor_class: int; nth_attack: int; damage_total: int; critical_multiplier: int;
    critical_threat: int; concealment: int; iteration_penalty: int;
    is_ranged: bool; target_is_creature: bool;
    effects_to_apply: array!(E.Effect); effects_to_remove: array!(E.Effect);
};
fn resolve_attack(_attacker: Creature, _target: object): Attack { var result: Attack; return result; }
fn resolve_attack_cooldown_ticks(_attacker: Creature, _ticks: int): int { return 1; }
)";

class WorkspaceAuthoringTest : public ::testing::Test {
protected:
    ConfigOptions previous;
    fs::path package = fs::path{"stdlib"} / "workspace_authoring_test";
    fs::path project;
    std::unique_ptr<StaticDirectory> container;
    CatalogViews views;
    BrowserCatalog catalog;
    Transport transport;
    WorkspaceStore store;
    WorkspaceAuthoring owner;
    WorkspaceStream stream;
    ObjectHandle root;
    Item* item = nullptr;
    std::vector<TextFieldSelection> selections;
    std::string error;
    void write(const fs::path& path, std::string_view bytes)
    {
        std::ofstream out{path, std::ios::binary};
        out << bytes;
        ASSERT_TRUE(out.good());
    }
    virtual bool existing_uuid() const { return true; }
    virtual bool seed_spawn_points() const { return false; }
    virtual bool seed_records() const { return false; }
    virtual bool seed_inventory() const { return false; }
    virtual size_t inventory_count() const { return 1; }
    virtual size_t document_count() const { return 1; }
    virtual int32_t grid_width() const { return 1; }
    virtual bool placement_blueprints() const { return false; }
    virtual bool seed_store_and_creature() const { return false; }
    virtual bool standalone_container_blueprints() const { return false; }
    virtual bool full_tileset_topology() const { return false; }
    void SetUp() override
    {
        nw::test::defer_game_services_restore();
        previous = kernel::config().options();
        kernel::services().shutdown();
        fs::create_directories(package / "data_specs");
        write(package / "resources.json", "[]");
        write(package / "package.json", R"({"name":"workspace-authoring-test","version":"1.0.0"})");
        write(package / "combat.smalls", combat);
        write(package / "propsets.smalls",
            "[[value_type]] type Entry { key: int; }; "
            "[[propset(Item)]] type State { value: int; history: array!(int); records: array!(Entry); }; "
            "[[propset(Creature)]] type CrState { level: int; }; "
            "[[propset(Store)]] type StState { markup: int; };\n");
        write(package / "profile.smalls", R"(
fn init(): bool { return true; }
import core.visual as V;
import core.item as I;
import core.array as A;
import core.replication as R;
import core.display as D;
import core.types as T;
from core.replication import { DerivedRecords };
from workspace_authoring_test.propsets import { State, Entry, CrState };
var record_edits_locked = false;
var reject_value_seven = false;
fn set_reject_value_seven(value: bool) { reject_value_seven = value; }
fn validate_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.Validation {
    if (reject_value_seven) {
        for (var row = 0; row < A.len(owners); row += 1) {
            var offset = cuts[row * 2 + 1];
            if (!reads[row] && fields[row] == "value" && after_i[offset] == 7) {
                return R.validation(R.validation_rejected, "forward edit to 7 rejected");
            }
        }
    }
    return R.validation();
}
fn resource_preparations(): array!(R.ResourcePreparation) {
    return {R.resource_preparation("append_source", "source_candidates", "workspace_authoring_test.propsets.State", "records")};
}
fn source_candidates(owners: array!(object), sources: array!(object), first: array!(int), counts: array!(int)): array!(array!(Entry)) {
    var result: array!(array!(Entry)) = {};
    for (var i = 0; i < A.len(owners); i += 1) {
        var rows: array!(Entry) = {};
        for (var row in get_propset!(State)(owners[i] as Item).records) { A.push(rows, row); }
        for (var j = 0; j < counts[i]; j += 1) {
            A.push(rows, Entry {key = get_propset!(State)(sources[first[i] + j] as Item).value});
        }
        A.push(result, rows);
    }
    return result;
}
fn set_record_edits_locked(value: bool) { record_edits_locked = value; }
var derive_record_cleanup = false;
fn enable_record_cleanup() { derive_record_cleanup = true; }
fn seed_record_values(owner: object) {
    var state = get_propset!(State)(owner as Item);
    A.clear(state.records);
    A.push(state.records, Entry {key = 7});
    A.push(state.records, Entry {key = 9});
}
fn prepare_primitive_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): R.PrimitivePreparation {
    var records: array!(DerivedRecords) = {};
    if (derive_record_cleanup) {
        for (var row = 0; row < A.len(owners); row += 1) {
            if (reads[row] || fields[row] != "value") { continue; }
            var offset = cuts[row * 2 + 1];
            if (after_i[offset] == 99) {
                A.push(records, DerivedRecords {row = row, schema = "workspace_authoring_test.propsets.State",
                    field = "records", source = "record_cleanup_candidates"});
            }
        }
    }
    return R.primitive_preparation(R.validation_accepted, "", records);
}
fn record_cleanup_candidates(indices: array!(int), owners: array!(object), schemas: array!(string), fields: array!(string),
    elements: array!(int), kinds: array!(int), reads: array!(bool), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool)): array!(array!(Entry)) {
    var result: array!(array!(Entry)) = {};
    for (var index in indices) {
        var state = get_propset!(State)(owners[index] as Item);
        var rows: array!(Entry) = {};
        for (var row in state.records) { if (row.key != 7) { A.push(rows, row); } }
        A.push(result, rows);
    }
    return result;
}
fn validate_array_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    kinds: array!(int), cuts: array!(int), before_i: array!(int), after_i: array!(int),
    before_f: array!(float), after_f: array!(float), before_b: array!(bool), after_b: array!(bool),
    before_s: array!(string), after_s: array!(string)): R.Validation {
    for (var i = 0; i < A.len(after_i); i += 1) {
        if (after_i[i] < 0) { return R.validation(R.validation_rejected, "negative history value"); }
    }
    return R.validation();
}
fn validate_record_assignments(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    for (var i = 0; i < A.len(after_i); i += 1) {
        if (after_i[i] < 0) { return R.validation(R.validation_rejected, "negative record value"); }
    }
    return R.validation();
}
fn validate_record_edits(owners: array!(object), schemas: array!(string), fields: array!(string),
    columns: array!(string), kinds: array!(int), extents: array!(int), cuts: array!(int),
    before_i: array!(int), after_i: array!(int), before_f: array!(float), after_f: array!(float),
    before_b: array!(bool), after_b: array!(bool), before_s: array!(string), after_s: array!(string)): R.Validation {
    if (record_edits_locked) { return R.validation(R.validation_rejected, "forward record edits locked"); }
    return validate_record_assignments(owners, schemas, fields, columns, kinds, extents, cuts,
        before_i, after_i, before_f, after_f, before_b, after_b, before_s, after_s);
}
fn project_marker_displays(objects: array!(object)): array!(D.MarkerDisplay) {
    if (A.len(objects) != 0) { panic("Authoring fixture contains unexpected markers"); }
    return {};
}
fn project_sound_displays(objects: array!(object)): array!(D.SoundDisplay) {
    if (A.len(objects) != 0) { panic("Authoring fixture contains unexpected sounds"); }
    return {};
}
fn project_creature_names(objects: array!(object), last: array!(bool)): array!(T.TextRef) {
    var result: array!(T.TextRef) = {};
    for (var i = 0; i < A.len(objects); i += 1) { A.push(result, T.make_text_ref(-1)); }
    return result;
}
import core.object as PlacementObjects;
import core.math as PlacementMath;
import core.item as AuthoringItem;
var fail_equipment_publication = false;
fn set_fail_equipment_publication(value: bool) { fail_equipment_publication = value; }
fn can_equip_item_for_authoring(_item: Item, _slot: int): bool { return true; }
fn publish_equipment_changes(_creature: Creature, _changes: array!(AuthoringItem.EquipmentChange), _authoring: bool) {
    if (fail_equipment_publication) {
        var empty: array!(int) = {};
        var _trap = empty[1];
    }
}
var reject_placements = false;
fn toggle_placement_policy() { reject_placements = !reject_placements; }
fn prepare_area_placements(_area: object, objects: array!(object), poses: array!(float)): R.Validation {
    if (reject_placements) { return R.validation(R.validation_rejected, "Fixture placement rejected"); }
    for (var i = 0; i < A.len(objects); i += 1) {
        var p = i * 9;
        if (!PlacementObjects.set_position(objects[i], PlacementMath.make_vec3(poses[p], poses[p + 1], poses[p + 2]))
            || !PlacementObjects.set_orientation(objects[i], PlacementMath.make_vec3(poses[p + 3], poses[p + 4], poses[p + 5]))
            || !PlacementObjects.set_scale(objects[i], PlacementMath.make_vec3(poses[p + 6], poses[p + 7], poses[p + 8]))) {
            return R.validation(R.validation_unavailable, "Fixture placement setter failed");
        }
    }
    return R.validation();
}
var reject_duplicates = false;
fn toggle_duplicate_policy() { reject_duplicates = !reject_duplicates; }
fn prepare_area_duplicates(_area: object, _sources: array!(object), _copies: array!(object)): R.Validation {
    if (reject_duplicates) { return R.validation(R.validation_rejected, "Fixture duplicate rejected"); }
    return R.validation();
}
var reject_insertions = false;
fn toggle_insertion_policy() { reject_insertions = !reject_insertions; }
fn validate_area_insertions(_area: object, _objects: array!(object), _cells: array!(int), _after: array!(int)): R.Validation {
    if (reject_insertions) { return R.validation(R.validation_rejected, "Fixture insertion rejected"); }
    return R.validation();
}
fn validate_tile_rows(_owners: array!(object), _cells: array!(int),
    _before: array!(int), after: array!(int), _removed: array!(object)): R.Validation {
    if (after[1] == 13) { return R.validation(R.validation_rejected, "Fixture height rejected"); }
    return R.validation();
}
fn project_item_displays(objects: array!(object)): array!(int) {
    var result: array!(int) = {};
    for (var i = 0; i < A.len(objects); i += 1) { A.push(result, 0); }
    return result;
}
fn project_model_uses(types: array!(int), _kinds: array!(int), _slots: array!(int),
    _parts: array!(int), _humanoid: array!(bool), _visible: array!(bool)): array!(int) {
    var result: array!(int) = {};
    for (var i = 0; i < A.len(types); i += 1) { A.push(result, 1); }
    return result;
}
fn object_instantiated(obj: object) {
    if ((obj is Item || obj is Creature || obj is Store) && !V.clear_visual(obj, 0)) { panic("Cannot prepare fixture visual"); }
    if (obj is Item && !I.set_item_layout(obj as Item, 1, 1)) { panic("Cannot prepare fixture item layout"); }
}
fn initialize_blueprints(objects: array!(object), names: array!(string),
    last_names: array!(string), races: array!(int), classes: array!(int),
    base_items: array!(int)): bool {
    for (var i = 0; i < A.len(objects); i += 1) {
        if (objects[i] is Creature) {
            var cr = get_propset!(CrState)(objects[i] as Creature);
            cr.level = 42;
        }
    }
    return true;
}
fn match_qualifier(_obj: object, _type: int, _subtype: int, _match: int, _value: int): bool { return true; }
)");
        ConfigOptions options;
        options.profile = "workspace_authoring_test";
        options.include_install = options.include_user = false;
        kernel::config().initialize(std::move(options));
        kernel::config().set_init_module("");
        ASSERT_NO_THROW(kernel::services().start());
        project = fs::temp_directory_path() / ("rollnw-authoring-" + server::detail::workspace_random_token());
        fs::create_directories(project / "shared/areas");
        project = fs::canonical(project);
        write(project / "rollnw.json", R"({"format":"rollnw.module","version":1,"module":"shared/module.ifo.json","roots":{"shared":"shared"}})");
        write(project / "shared/module.ifo.json", R"({"$type":"IFO","name":"fixture"})");
        ASSERT_TRUE(store.create(project, error)) << error;
        const WorkspaceStreamGrant grant{"fixture", std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()};
        ASSERT_TRUE(store.create_streams({&grant, 1}, {&stream, 1}, error)) << error;
        catalog.world = 41;
        views.generation = catalog.generation;
        views.authority.world = catalog.world;
        views.authority.service_generation = kernel::services().generation();
        smalls::PropsetViewDefinition view{"state", {{"workspace_authoring_test.propsets.State", "value"}, {"workspace_authoring_test.propsets.State", "history"}}};
        const std::array assignments{smalls::PropsetAssignmentDefinition{"workspace_authoring_test.propsets.State", "records"}, smalls::PropsetAssignmentDefinition{"workspace_authoring_test.propsets.State", "history"},
            smalls::PropsetAssignmentDefinition{"workspace_authoring_test.propsets.State", "value"}};
        PropsetViewBindings compiled;
        ASSERT_TRUE(declare_propset_views(kernel::runtime(), 41, 5, {&view, 1}, compiled, error, {}, assignments)) << error;
        views.authority.propset_bindings = compiled.fields();
        const std::array texts{smalls::TextAssignmentDefinition{"label", ObjectTextStorage::object_name},
            smalls::TextAssignmentDefinition{"tag", ObjectTextStorage::object_tag}};
        ASSERT_TRUE(declare_text_assignments(kernel::runtime(), 41, 5, texts, views.authority.text_bindings, error)) << error;
        const smalls::TileFieldDefinition tile{"workspace_authoring_test.Terrain", "elevation", AreaTileField::height, {}};
        ASSERT_TRUE(declare_tile_fields(kernel::runtime(), 41, 5, {&tile, 1}, views.authority.tile_bindings, error)) << error;
        auto* area = kernel::objects().make<Area>();
        area->name.add(LanguageID::english, "Fixture area");
        area->width = area->height = grid_width();
        area->tiles.resize(static_cast<size_t>(area->width) * area->height);
        area->tileset_resref = Resref{"authoring_tiles"};
        if (full_tileset_topology()) {
            write(project / "authoring_tiles.set",
                "[GENERAL]\nTransition=5\nDefault=Grass\n"
                "[TERRAIN TYPES]\nCount=1\n[TERRAIN0]\nName=Grass\n"
                "[CROSSER TYPES]\nCount=0\n"
                "[TILES]\nCount=1\n[TILE0]\nModel=\n"
                "TopLeft=Grass\nTopLeftHeight=0\nTopRight=Grass\nTopRightHeight=0\n"
                "BottomLeft=Grass\nBottomLeftHeight=0\nBottomRight=Grass\nBottomRightHeight=0\n"
                "Top=\nRight=\nBottom=\nLeft=\n");
        } else {
            write(project / "authoring_tiles.set", "[GENERAL]\nTransition=5\n[TILES]\nCount=1\n[TILE0]\nModel=\n");
        }
        item = kernel::objects().make<Item>();
        item->name.add(LanguageID::english, "Initial");
        if (existing_uuid()) { item->uuid = *uuids::uuid::from_string("12345678-1234-4234-8234-123456789abc"); }
        if (seed_records()) {
            const auto seeded = kernel::runtime().execute_script("workspace_authoring_test.profile", "seed_record_values",
                {smalls::Value::make_object(item->handle())});
            ASSERT_TRUE(seeded.ok()) << seeded.error_message;
        }
        if (seed_spawn_points()) {
            ASSERT_TRUE(kernel::objects().components().set_position(item->handle(), glm::vec3{0}));
            const std::array points{ObjectSpawnPoint{{1, 2, 3}, 0.5f}};
            ASSERT_TRUE(kernel::objects().components().set_spawn_points(item->handle(), points));
        }
        if (seed_inventory()) {
            auto* grid = kernel::objects().components().get_or_create_inventory(*item, 1, 4, 4);
            for (size_t i = 0; i < inventory_count(); ++i) {
                auto* member = kernel::objects().make<Item>();
                member->uuid = *uuids::uuid::from_string(i == 0
                        ? "22345678-1234-4234-8234-123456789abc"
                        : "32345678-1234-4234-8234-123456789abc");
                auto* layout = kernel::objects().components().get_or_create_item_layout(member->handle());
                layout->inventory_width = layout->inventory_height = 1;
                ASSERT_TRUE(grid->add_item(member));
            }
        }
        area->items.push_back(item);
        if (seed_store_and_creature()) {
            auto* store_obj = kernel::objects().make<Store>();
            store_obj->uuid = *uuids::uuid::from_string("42345678-1234-4234-8234-123456789abc");
            store_obj->resref = Resref{"fixture_store"};
            (void)store_obj->inventory();
            area->stores.push_back(store_obj);

            auto* creature = kernel::objects().make<Creature>();
            creature->uuid = *uuids::uuid::from_string("52345678-1234-4234-8234-123456789abc");
            creature->resref = Resref{"fixture_cr"};
            (void)creature->inventory();
            area->creatures.push_back(creature);
        }
        nlohmann::json json;
        serialize(area, json);
        ASSERT_TRUE(json.is_object());
        auto bytes = json.dump();
        kernel::objects().destroy(area->handle());
        std::vector<uint32_t> ids;
        std::vector<ObjectHandle> roots(document_count());
        for (size_t i = 0; i < document_count(); ++i) {
            const auto name = i == 0 ? std::string{"one"} : "area_" + std::to_string(i);
            const auto relative = "areas/" + name + ".caf.json";
            const auto raw_path = project / "shared" / relative;
            write(raw_path, bytes);
            const auto path = fs::canonical(raw_path);
            ids.push_back(static_cast<uint32_t>(i + 1));
            catalog.resources.push_back({ids.back(), static_cast<uint32_t>(bytes.size()), ResourceType::caf, relative, name, "json", false});
            catalog.sources.push_back({path, fs::last_write_time(path)});
        }
        kernel::resman().unfreeze();
        if (placement_blueprints()) {
            write(project / "module.ifo.json", "{}");
            auto blueprint = json["items"][0];
            blueprint["components"].erase("location");
            blueprint["components"].erase("scale");
            blueprint["components"].erase("inventory");
            if (seed_inventory()) {
                blueprint["components"]["item_layout"] = {{"inventory_width", 1}, {"inventory_height", 1}};
            }
            blueprint["object"]["resref"] = "placed_leaf";
            blueprint["object"]["source_extension"] = "preserve";
            for (const auto* name : {"placed_leaf", "placed_root"}) {
                if (std::string_view{name} == "placed_root") {
                    blueprint["object"]["resref"] = name;
                    blueprint["components"]["inventory"] = nlohmann::json::array({{{"item", "placed_leaf"}, {"position", {0, 0}}}});
                }
                const auto relative = std::string{name} + ".uti.json";
                const auto encoded = blueprint.dump();
                const auto raw_path = project / "shared" / relative;
                write(raw_path, encoded);
                const auto path = fs::canonical(raw_path);
                catalog.resources.push_back({static_cast<uint32_t>(catalog.resources.size() + 1),
                    static_cast<uint32_t>(encoded.size()), ResourceType::uti, relative, name, "json", false});
                catalog.sources.push_back({path, fs::last_write_time(path)});
            }
            if (standalone_container_blueprints() && seed_store_and_creature()) {
                auto cr_bp = json["creatures"][0];
                cr_bp["components"].erase("location");
                cr_bp["components"].erase("scale");
                cr_bp["object"]["resref"] = "standalone_cr";
                cr_bp["object"]["source_extension"] = "preserve";
                const auto cr_bytes = cr_bp.dump();
                write(project / "shared/standalone_cr.utc.json", cr_bytes);
                const auto cr_path = fs::canonical(project / "shared/standalone_cr.utc.json");
                catalog.resources.push_back({static_cast<uint32_t>(catalog.resources.size() + 1),
                    static_cast<uint32_t>(cr_bytes.size()), ResourceType::utc, "standalone_cr.utc.json", "standalone_cr", "json", false});
                catalog.sources.push_back({cr_path, fs::last_write_time(cr_path)});

                auto st_bp = json["stores"][0];
                st_bp["components"].erase("location");
                st_bp["components"].erase("scale");
                st_bp["object"]["resref"] = "standalone_st";
                st_bp["object"]["source_extension"] = "preserve";
                const auto st_bytes = st_bp.dump();
                write(project / "shared/standalone_st.utm.json", st_bytes);
                const auto st_path = fs::canonical(project / "shared/standalone_st.utm.json");
                catalog.resources.push_back({static_cast<uint32_t>(catalog.resources.size() + 1),
                    static_cast<uint32_t>(st_bytes.size()), ResourceType::utm, "standalone_st.utm.json", "standalone_st", "json", false});
                catalog.sources.push_back({st_path, fs::last_write_time(st_path)});
            }
            ASSERT_TRUE(kernel::resman().load_module(project));
            catalog.container = kernel::resman().module_container();
            catalog.container->visit([&](Resource, const ContainerKey* key) {
                const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
                for (auto& source : catalog.sources) {
                    if (path_to_string(source.path) == entry->path) { source.key = key; }
                }
            });
        } else {
            container = std::make_unique<StaticDirectory>(project);
            catalog.container = container.get();
            ASSERT_TRUE(kernel::resman().add_custom_container(container.get(), false));
        }
        kernel::resman().build_registry();
        ASSERT_NE(kernel::tilesets().load("authoring_tiles"), nullptr);
        for (size_t first = 0; first < ids.size(); first += browser_request_limit) {
            const auto count = std::min(size_t{browser_request_limit}, ids.size() - first);
            ASSERT_TRUE(load_catalog_areas(views, catalog, std::span{ids}.subspan(first, count),
                std::span{roots}.subspan(first, count), error))
                << error;
        }
        root = roots.front();
        item = kernel::objects().get<Area>(root)->items[0];
        if (seed_inventory()) {
            auto& grid = item->inventory();
            ASSERT_EQ(grid.items.size(), inventory_count());
            for (const auto& member : grid.items) {
                auto* layout = kernel::objects().components().get_or_create_item_layout(member.item.as<ObjectHandle>());
                layout->inventory_width = layout->inventory_height = 1;
            }
            ASSERT_TRUE(grid.instantiate());
        }
        for (const auto loaded : roots) {
            selections.push_back({kernel::objects().get<Area>(loaded)->items[0]->handle(), 1, Language::to_runtime_id(LanguageID::english, false)});
        }
        ASSERT_TRUE(initialize_workspace_authoring(store, project, views, catalog, transport, owner, error)) << error;
    }
    void TearDown() override
    {
        if (owner.ready()) { EXPECT_TRUE(close_workspace_authoring(owner, error)) << error; }
        for (auto& allocation : views.allocations) {
            allocation.authoring_retained = false;
        }
        if (views.authority.service_generation) { EXPECT_TRUE(release_catalog_views(views, error)) << error; }
        store.close();
        kernel::services().shutdown();
        container.reset();
        fs::remove_all(project);
        fs::remove_all(package);
        kernel::config().initialize(previous);
    }
    void sql(const char* statement)
    {
        sqlite3* db = nullptr;
        ASSERT_EQ(sqlite3_open(path_to_string(project / ".rollnw/workspace.sqlite3").c_str(), &db), SQLITE_OK);
        const auto result = sqlite3_exec(db, statement, nullptr, nullptr, nullptr);
        const std::string diagnostic = sqlite3_errmsg(db);
        sqlite3_close(db);
        ASSERT_EQ(result, SQLITE_OK) << diagnostic;
    }
    std::string source() const
    {
        std::ifstream file{project / "shared/areas/one.caf.json", std::ios::binary};
        return {std::istreambuf_iterator<char>{file}, {}};
    }
    WorkspaceIntent edit(std::string value)
    {
        WorkspaceIntent request;
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 1;
        const auto admitted = grant();
        EXPECT_TRUE(capture_workspace_assignments(owner, admitted, {}, selections, request.assignments, error)) << error;
        if (!request.assignments.localized.empty()) { request.assignments.localized[0].desired = std::move(value); }
        return request;
    }
    WorkspaceAuthoringGrant grant() { return {stream.number, 41, 5, {}, selections}; }
    WorkspaceIntent removals()
    {
        const WorkspaceAreaMemberGrant target{root, item->handle()};
        auto admitted = grant();
        admitted.removals = {&target, 1};
        WorkspaceIntent request;
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 1;
        request.kind = WorkspaceIntentKind::remove_members;
        request.assignments.propsets.world = 41;
        request.assignments.propsets.generation = 5;
        EXPECT_TRUE(capture_workspace_removals(owner, admitted, {&target, 1}, request.members, error)) << error;
        return request;
    }
};

class WorkspacePlacementSources : public WorkspaceAuthoringTest {
    bool placement_blueprints() const override { return true; }

protected:
    bool prepare_preview(uint64_t request, WorkspacePlacementPreview& output)
    {
        const Resource selected{Resref{"placed_root"}, ResourceType::uti};
        WorkspacePlacementPreview staged;
        staged.request = request;
        staged.area = root;
        ViewObjectRows visuals;
        if (!prepare_workspace_blueprint_previews(owner, root, {&selected, 1}, staged.objects, staged.sources, visuals, error)) { return false; }
        EXPECT_EQ(staged.objects.operations().owners[0].path, "shared/areas/one.caf.json");
        output = std::move(staged);
        return true;
    }
};

TEST_F(WorkspacePlacementSources, DropCommitsRetriesUndoesRedoesAndCheckpointsSameHandles)
{
    const auto before = source();
    const auto base_count = kernel::objects().object_count();
    WorkspacePlacementPreview preview;
    ASSERT_TRUE(prepare_preview(7, preview)) << error;
    const auto inserted = preview.objects.selection()[0];
    auto admitted = grant();
    admitted.preview = &preview;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    request.kind = WorkspaceIntentKind::place_members;
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    request.drop = {7, root, {{{2, 3, 0}, {0, 1, 0}, {2, 2, 2}}}};
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    EXPECT_EQ(result.created, std::vector<ObjectHandle>{inserted});
    EXPECT_TRUE(preview.objects.roots().empty());
    const auto* area = kernel::objects().get<Area>(root);
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items[1]->handle(), inserted);
    const auto* spatial = kernel::objects().components().find_spatial(inserted);
    ASSERT_NE(spatial, nullptr);
    EXPECT_EQ(spatial->position, request.drop.poses[0].position);
    EXPECT_EQ(spatial->scale, request.drop.poses[0].scale);
    EXPECT_EQ(spatial->area, root.id);
    EXPECT_EQ(kernel::objects().object_count(), base_count + 2);
    EXPECT_EQ(source(), before);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    const auto archive = entry->memberships.members[0].archive;
    admitted.preview = nullptr;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.commit, 1);
    EXPECT_TRUE(result.created.empty());
    EXPECT_FALSE(result.history.changed);
    EXPECT_EQ(kernel::objects().object_count(), base_count + 2);
    WorkspaceAreaMemberGrant target{root, inserted};
    admitted.removals = {&target, 1};
    request.kind = WorkspaceIntentKind::compensate;
    request.drop = {};
    for (int64_t seq = 2; seq <= 3; ++seq) {
        entry = owner.history()->find({stream.number, 1});
        request.sequence = seq;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_TRUE(kernel::objects().valid(inserted));
        EXPECT_EQ(area->items.size(), seq == 2 ? 1u : 2u);
        EXPECT_EQ(kernel::objects().components().find_spatial(inserted)->area, seq == 2 ? object_invalid : root.id);
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        auto expected = nlohmann::json::parse(before);
        if (seq == 3) { expected["items"].push_back(nlohmann::json::parse(archive)); }
        EXPECT_EQ(nlohmann::json::parse(source()), expected);
    }
    EXPECT_EQ(store.commit_sequence(), 3);
}

TEST_F(WorkspacePlacementSources, DropRejectsMissingGrantStaleCutAndPoliciesWithoutInsertion)
{
    const auto count = kernel::objects().object_count();
    const auto before = source();
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.kind = WorkspaceIntentKind::place_members;
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    request.drop = {7, root, {{{2, 3, 0}, {1, 0, 0}, {1, 1, 1}}}};
    for (int mode = 0; mode < 4; ++mode) {
        WorkspacePlacementPreview preview;
        ASSERT_TRUE(prepare_preview(7, preview)) << error;
        const auto inserted = preview.objects.selection()[0];
        auto admitted = grant();
        admitted.preview = mode ? &preview : nullptr;
        if (mode == 1) { ++preview.sources.content_revision; }
        if (mode == 2) { ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_placement_policy").ok()); }
        if (mode == 3) {
            ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_placement_policy").ok());
            ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_insertion_policy").ok());
        }
        request.sequence = mode + 1;
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected) << result.outcome.diagnostic;
        EXPECT_EQ(owner.history()->find({stream.number, request.sequence}), nullptr);
        EXPECT_TRUE(result.created.empty());
        EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
        if (mode >= 2) { EXPECT_FALSE(kernel::objects().valid(inserted)); }
        preview = {};
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(source(), before);
    }
}

TEST_F(WorkspacePlacementSources, DropSqlFailureReleasesConsumedPreviewAndFencesHost)
{
    const auto count = kernel::objects().object_count();
    const auto before = source();
    WorkspacePlacementPreview preview;
    ASSERT_TRUE(prepare_preview(7, preview)) << error;
    auto admitted = grant();
    admitted.preview = &preview;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    request.kind = WorkspaceIntentKind::place_members;
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    request.drop = {7, root, {{{2, 3, 0}, {1, 0, 0}, {1, 1, 1}}}};
    sql("CREATE TRIGGER fail_drop BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'drop fixture failure'); END");
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_TRUE(owner.fenced());
    EXPECT_TRUE(store.fenced());
    EXPECT_TRUE(preview.objects.roots().empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.commit_sequence(), 0);
    sql("DROP TRIGGER fail_drop");
}

TEST_F(WorkspacePlacementSources, HostPreviewPreparationRejectsBadSourcesWithoutReplacingOutputs)
{
    const auto initial_count = kernel::objects().object_count();
    const auto sequence = store.commit_sequence();
    const Resource source{Resref{"placed_root"}, ResourceType::uti};
    PreparedWorkspaceInsertions prepared;
    WorkspacePlacementSourceCuts cuts;
    ViewObjectRows visuals;
    ASSERT_TRUE(prepare_workspace_blueprint_previews(owner, root, {&source, 1}, prepared, cuts, visuals, error)) << error;
    ASSERT_EQ(prepared.selection().size(), 1u);
    const auto retained = prepared.selection()[0];
    const auto retained_cuts = cuts;
    const auto retained_visuals = visuals;
    EXPECT_EQ(kernel::objects().object_count(), initial_count + 2);
    EXPECT_EQ(prepared.operations().owners[0].path, "shared/areas/one.caf.json");
    const std::array sources{source, Resource{Resref{"missing_preview_source"}, ResourceType::uti}};
    EXPECT_FALSE(prepare_workspace_blueprint_previews(owner, root, sources, prepared, cuts, visuals, error));
    EXPECT_FALSE(prepare_workspace_blueprint_previews(owner, item->handle(), {&source, 1}, prepared, cuts, visuals, error));
    EXPECT_FALSE(prepare_workspace_blueprint_previews(owner, root, {}, prepared, cuts, visuals, error));
    EXPECT_EQ(prepared.selection()[0], retained);
    EXPECT_TRUE(kernel::objects().valid(retained));
    EXPECT_EQ(cuts, retained_cuts);
    EXPECT_EQ(visuals, retained_visuals);
    EXPECT_EQ(kernel::objects().object_count(), initial_count + 2);
    EXPECT_EQ(store.commit_sequence(), sequence);
    prepared = {};
    EXPECT_EQ(kernel::objects().object_count(), initial_count);
}

TEST_F(WorkspacePlacementSources, ResourceRecordsUseAcceptedBlueprintValuesAndReleaseTemporaryGraphs)
{
    const uint32_t id = 3;
    ObjectHandle authored;
    ASSERT_TRUE(load_catalog_objects(views, catalog, {&id, 1}, {&authored, 1}, error)) << error;
    const auto count = kernel::objects().object_count();
    const auto tags = kernel::objects().tag_count();
    const auto disk = nw::server::detail::read_workspace_file(project / "shared/placed_root.uti.json", workspace_document_limit);
    const std::array sources{Resource{Resref{"placed_root"}, ResourceType::uti}, Resource{Resref{"placed_root"}, ResourceType::uti}};
    const smalls::ProfileResourceSelection selection{item->handle(), 0, 0, 2};
    std::vector<smalls::ProfileRecordCandidate> candidates;
    WorkspacePlacementSourceCuts cuts;
    ASSERT_TRUE(prepare_workspace_resource_records(owner, {&selection, 1}, sources, candidates, cuts, error)) << error;
    ASSERT_EQ(candidates.size(), 1u);
    EXPECT_EQ(candidates[0].desired.integers, (std::vector<int32_t>{0, 0}));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().tag_count(), tags);
    const auto original_cuts = cuts;
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "value", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetRequestedField selected{{authored, uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1};
    auto admitted = grant();
    admitted.primitives = {&selected, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
    request.assignments.propsets.desired.integers[0] = 17;
    WorkspaceAuthoringResult accepted;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&accepted, 1}, error)) << error;
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    ASSERT_TRUE(prepare_workspace_resource_records(owner, {&selection, 1}, sources, candidates, cuts, error)) << error;
    EXPECT_EQ(candidates[0].desired.integers, (std::vector<int32_t>{17, 17}));
    EXPECT_FALSE(validate_workspace_placement_sources(owner, original_cuts, error));
    EXPECT_TRUE(validate_workspace_placement_sources(owner, cuts, error)) << error;
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / "shared/placed_root.uti.json", workspace_document_limit), disk);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().tag_count(), tags);
    const auto retained = candidates[0].desired;
    const auto retained_cuts = cuts;
    const Resource missing{Resref{"absent_record_source"}, ResourceType::uti};
    auto bad = selection;
    bad.count = 1;
    EXPECT_FALSE(prepare_workspace_resource_records(owner, {&bad, 1}, {&missing, 1}, candidates, cuts, error));
    bad.owner = root; // Live but wrong propset type: fails after materialization.
    EXPECT_FALSE(prepare_workspace_resource_records(owner, {&bad, 1}, std::span{sources}.first(1), candidates, cuts, error));
    EXPECT_EQ(candidates[0].desired, retained);
    EXPECT_EQ(cuts, retained_cuts);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().tag_count(), tags);
    EXPECT_EQ(store.commit_sequence(), 1);

    const auto record_field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(record_field, schema->fields.end());
    const PropsetGrantedField record_target{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(record_field - schema->fields.begin() + 1)};
    admitted.records = {&record_target, 1};
    ObjectAssignmentBatch baseline;
    const auto capture_records = [&] {
        return capture_workspace_assignments(owner, admitted, {}, {}, baseline, error,
            {}, {}, {}, {}, {}, {}, {}, {}, {&record_target, 1});
    };
    ASSERT_TRUE(capture_records()) << error;
    WorkspaceIntent drop;
    drop.store_token = store.token();
    drop.stream = stream.number;
    drop.sequence = 2;
    drop.kind = WorkspaceIntentKind::resource_records;
    drop.assignments.propsets.world = 41;
    drop.assignments.propsets.generation = 5;
    drop.resource_records = {{record_target, baseline.records.fields[0].version, "append_source", 0, 2}};
    drop.resources = {{"placed_root", uint32_t(ResourceType::uti)}, {"placed_root", uint32_t(ResourceType::uti)}};
    ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "set_record_edits_locked", {smalls::Value::make_bool(true)}).ok());
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&drop, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    const auto inserted = result.history;
    const auto drop_commit = result.outcome.commit;
    ASSERT_TRUE(capture_records()) << error;
    EXPECT_EQ(baseline.records.fields[0].expected.integers, (std::vector<int32_t>{17, 17}));
    request.sequence = 3;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
    request.assignments.propsets.desired.integers[0] = 29;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    auto stale_grant = admitted;
    stale_grant.world = 0;
    stale_grant.records = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&stale_grant, 1}, {&drop, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(result.outcome.commit, drop_commit); // Receipt precedes epoch checks and source reload.
    ASSERT_TRUE(capture_records()) << error;
    EXPECT_EQ(baseline.records.fields[0].expected.integers, (std::vector<int32_t>{17, 17}));
    WorkspaceIntent history;
    history.store_token = store.token();
    history.stream = stream.number;
    history.kind = WorkspaceIntentKind::compensate;
    history.assignments.propsets.world = 41;
    history.assignments.propsets.generation = 5;
    history.sequence = 4;
    history.compensation = {inserted.reference, inserted.transition, inserted.phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&history, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    ASSERT_TRUE(capture_records()) << error;
    EXPECT_TRUE(baseline.records.fields[0].expected.integers.empty());
    history.sequence = 5;
    history.compensation = {result.history.reference, result.history.transition, result.history.phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&history, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    ASSERT_TRUE(capture_records()) << error;
    EXPECT_EQ(baseline.records.fields[0].expected.integers, (std::vector<int32_t>{17, 17}));
    auto arbitrary = drop;
    arbitrary.sequence = 6;
    arbitrary.kind = WorkspaceIntentKind::assign;
    arbitrary.resource_records.clear();
    arbitrary.resources.clear();
    arbitrary.assignments = baseline;
    auto& desired = arbitrary.assignments.records.fields[0].desired;
    desired.integers.push_back(33);
    ++desired.count;
    ++desired.total;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&arbitrary, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("forward record edits locked"), std::string::npos);
    drop.sequence = 7; // Original revision is stale, even though sources still exist.
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&drop, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    const auto saved = nlohmann::json::parse(source());
    EXPECT_EQ(saved["items"][0]["workspace_authoring_test.propsets.State"]["records"],
        nlohmann::json::parse(R"([{"key":17},{"key":17}])"));
}

TEST_F(WorkspacePlacementSources, PeerPreviewRetentionCancelsReplacesAndExpiresWithoutSourceStorage)
{
    World world{catalog.world, kernel::services().generation(), {{1}, {1}}};
    transport.world = &world;
    transport.authoring = &owner;
    transport.view_authority = &views.authority;
    transport.toolset_text_authoring = true;
    transport.connections.resize(2);
    auto cleanup = scope_exit([&] { transport.connections.clear(); transport.world = nullptr; });
    const auto root_slot = std::ranges::find(views.authority.roots, root,
                               [](const auto& row) { return row.source.object; })
        - views.authority.roots.begin();
    ASSERT_LT(root_slot, views.authority.roots.size());
    for (uint32_t i = 0; i < 2; ++i) {
        auto& peer = transport.connections[i];
        peer.session_index = i;
        peer.grant_generation = 1;
        peer.dependencies_ready = true;
        peer.workspace_stream = stream.number;
        peer.subscriptions.grant.capabilities = read_area_views | read_toolset_views;
        peer.subscriptions.grant.areas = {root};
        ViewSubscription view;
        view.phase = ViewInterestPhase::live;
        view.root = static_cast<uint32_t>(root_slot);
        view.accepted.area = root;
        view.accepted.key = {ViewKind::area, {catalog.world, 1, views.authority.sequence}};
        peer.subscriptions.rows.push_back(std::move(view));
    }
    const auto count = kernel::objects().object_count();
    std::array<WorkspacePlacementPreview, 2> input;
    ASSERT_TRUE(prepare_preview(1, input[0])) << error;
    ASSERT_TRUE(prepare_preview(1, input[1])) << error;
    ASSERT_TRUE(validate_workspace_placement_sources(owner, input[0].sources, error)) << error;
    EXPECT_EQ(kernel::objects().object_count(), count + 4);
    const std::array<uint32_t, 2> peers{0, 1};
    transport.connections[1].dependencies_ready = false;
    EXPECT_FALSE(retain_transport_placement_previews(transport, peers, input, 100, error));
    EXPECT_FALSE(input[0].objects.roots().empty());
    EXPECT_FALSE(input[1].objects.roots().empty());
    EXPECT_FALSE(transport.connections[0].placement_preview);
    transport.connections[1].dependencies_ready = true;
    ++input[1].sources.runtime;
    EXPECT_FALSE(retain_transport_placement_previews(transport, peers, input, 100, error));
    EXPECT_FALSE(input[0].objects.roots().empty());
    EXPECT_FALSE(transport.connections[0].placement_preview);
    --input[1].sources.runtime;
    ASSERT_TRUE(retain_transport_placement_previews(transport, peers, input, 100, error)) << error;
    EXPECT_TRUE(input[0].objects.roots().empty());
    EXPECT_TRUE(input[1].objects.roots().empty());
    EXPECT_EQ(kernel::objects().object_count(), count + 4);
    const auto first = transport.connections[0].placement_preview->value.objects.selection()[0];
    const auto second = transport.connections[1].placement_preview->value.objects.selection()[0];
    EXPECT_NE(first, second);
    EXPECT_GT(transport.connections[0].placement_preview->bytes, 0u);
    EXPECT_EQ(transport.connections[0].placement_preview->objects, 2u);
    const auto stage_transfer = [&](uint32_t index, ViewKind kind = ViewKind::object_visuals) {
        auto& connection = transport.connections[index];
        connection.view_send.begin.key = {kind, {catalog.world, connection.placement_preview->value.request, views.authority.sequence}};
        connection.view_send.phase = ViewTransferPhase::active;
        connection.view_send.bytes = "pending preview bytes";
    };
    stage_transfer(0);
    stage_transfer(1);
    const uint32_t peer = 0;
    uint64_t request = 2;
    ASSERT_TRUE(release_transport_placement_previews(transport, {&peer, 1}, {&request, 1}, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(first)); // Late/wrong cancel is inert.
    EXPECT_FALSE(transport.connections[0].view_send.bytes.empty());
    request = 1;
    ASSERT_TRUE(release_transport_placement_previews(transport, {&peer, 1}, {&request, 1}, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(first));
    EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
    EXPECT_EQ(transport.connections[0].view_send.phase, ViewTransferPhase::idle);
    EXPECT_FALSE(transport.connections[1].view_send.bytes.empty());
    EXPECT_TRUE(kernel::objects().valid(second));
    ASSERT_TRUE(prepare_preview(2, input[0])) << error;
    const auto measured_bytes = transport.connections[1].placement_preview->bytes;
    transport.connections[1].placement_preview->bytes = catalog_area_bytes_limit;
    EXPECT_FALSE(retain_transport_placement_previews(transport, {&peers[1], 1}, {&input[0], 1}, 200, error));
    EXPECT_FALSE(input[0].objects.roots().empty());
    EXPECT_TRUE(kernel::objects().valid(second));
    transport.connections[1].placement_preview->bytes = measured_bytes;
    ASSERT_TRUE(retain_transport_placement_previews(transport, {&peers[1], 1}, {&input[0], 1}, 200, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(second));
    EXPECT_TRUE(transport.connections[1].view_send.bytes.empty());
    stage_transfer(1);
    EXPECT_EQ(kernel::objects().object_count(), count + 2);
    ASSERT_TRUE(prepare_preview(2, input[0])) << error;
    EXPECT_FALSE(retain_transport_placement_previews(transport, {&peers[1], 1}, {&input[0], 1}, 200, error));
    EXPECT_FALSE(input[0].objects.roots().empty());
    input[0] = {};
    transport.connections[1].subscriptions.rows[0].phase = ViewInterestPhase::receiving;
    expire_transport_placement_previews(transport, 201);
    ASSERT_TRUE(transport.connections[1].placement_preview); // Pending delta retains the scope.
    expire_transport_placement_previews(transport, 200 + view_transfer_lease_ms);
    EXPECT_FALSE(transport.connections[1].placement_preview);
    EXPECT_TRUE(transport.connections[1].view_send.bytes.empty());
    EXPECT_EQ(kernel::objects().object_count(), count);
    ASSERT_TRUE(prepare_preview(2, input[0])) << error;
    ASSERT_TRUE(retain_transport_placement_previews(transport, {&peer, 1}, {&input[0], 1}, 300, error)) << error;
    stage_transfer(0, ViewKind::area); // Same correlation, unrelated payload must survive.
    transport.connections[0].subscriptions.rows.clear();
    expire_transport_placement_previews(transport, 301);
    EXPECT_FALSE(transport.connections[0].placement_preview);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_FALSE(transport.connections[0].view_send.bytes.empty());
    transport.connections[0].view_send = {};
    transport.connections[0].subscriptions.rows = transport.connections[1].subscriptions.rows;
    transport.connections[0].subscriptions.rows[0].phase = ViewInterestPhase::live;
    for (uint64_t next = 3; next <= 4; ++next) {
        ASSERT_TRUE(prepare_preview(next, input[0])) << error;
        ASSERT_TRUE(retain_transport_placement_previews(transport, {&peer, 1}, {&input[0], 1}, 400, error)) << error;
        stage_transfer(0);
        if (next == 3) {
            ++world.sessions[0].generation;
        } else {
            transport.connections[0].closed = true;
        }
        expire_transport_placement_previews(transport, 401);
        EXPECT_FALSE(transport.connections[0].placement_preview);
        EXPECT_TRUE(transport.connections[0].view_send.bytes.empty());
        EXPECT_EQ(kernel::objects().object_count(), count);
        world.sessions[0].generation = 1;
    }
}

TEST_F(WorkspacePlacementSources, CompositionIncludesCommittedRootAndDependencyBeforeCheckpoint)
{
    const std::array<uint32_t, 2> ids{2, 3}; // Leaf then root in the fixture catalog.
    std::array<ObjectHandle, 2> authored;
    ASSERT_TRUE(load_catalog_objects(views, catalog, ids, authored, error)) << error;
    const auto leaf_before = nw::server::detail::read_workspace_file(project / "shared/placed_leaf.uti.json", workspace_document_limit);
    const auto root_before = nw::server::detail::read_workspace_file(project / "shared/placed_root.uti.json", workspace_document_limit);
    const BlueprintResourceRoot selected{91, {Resref{"placed_root"}, ResourceType::uti}};
    CatalogBlueprintSources sources;
    ASSERT_TRUE(read_resource_blueprints(catalog.world, catalog.generation, {&selected, 1}, sources, error)) << error;
    CatalogBlueprints templates;
    templates.world = sources.data().world;
    templates.generation = sources.data().generation;
    templates.service_generation = sources.data().service_generation;
    templates.resource_generation = sources.data().resource_generation;
    ObjectHandle preview;
    ASSERT_TRUE(load_catalog_blueprints(templates, sources, {&preview, 1}, error)) << error;
    auto cleanup = scope_exit([&] { EXPECT_TRUE(release_catalog_blueprints(templates, {&selected.id, 1}, error)) << error; });
    nlohmann::json before, archive;
    WorkspacePlacementSourceCuts original, comparison;
    ASSERT_TRUE(compose_workspace_placement_archives(owner, templates, sources, {&before, 1}, original, error)) << error;
    ASSERT_EQ(original.sources.size(), sources.data().sources.size());
    ASSERT_TRUE(capture_workspace_placement_sources(owner, sources, comparison, error)) << error;
    EXPECT_EQ(original, comparison);
    ASSERT_TRUE(validate_workspace_placement_sources(owner, original, error)) << error;
    ASSERT_TRUE(compose_workspace_placement_archives(owner, templates, sources, {&archive, 1}, comparison, error)) << error;
    EXPECT_EQ(original, comparison); // Fresh instance UUIDs are not a source change.
    EXPECT_NE(before.at("object").at("uuid"), archive.at("object").at("uuid"));
    const auto count = kernel::objects().object_count();
    const std::array fields{TextFieldSelection{authored[0], 1, Language::to_runtime_id(LanguageID::english, false)},
        TextFieldSelection{authored[1], 1, Language::to_runtime_id(LanguageID::english, false)}};
    auto admitted = grant();
    admitted.texts = fields;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, fields, request.assignments, error)) << error;
    ASSERT_EQ(request.assignments.localized.size(), 2u);
    for (auto& row : request.assignments.localized) {
        row.desired = row.target.owner == authored[0] ? "Accepted leaf" : "Accepted root";
    }
    WorkspaceAuthoringResult accepted;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&accepted, 1}, error)) << error;
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    ASSERT_TRUE(compose_workspace_placement_archives(owner, templates, sources, {&archive, 1}, comparison, error)) << error;
    EXPECT_NE(original, comparison);
    EXPECT_FALSE(validate_workspace_placement_sources(owner, original, error));
    ASSERT_TRUE(validate_workspace_placement_sources(owner, comparison, error)) << error;
    for (const auto& row : comparison.sources) {
        EXPECT_TRUE(row.document == 2 || row.document == 3);
        EXPECT_NE(row.root, ObjectHandle{});
        EXPECT_EQ(row.changed_sequence, 1u);
    }
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto& leaf = archive.at("components").at("inventory")[0].at("item");
    EXPECT_NE(archive.at("object").at("name").dump().find("Accepted root"), std::string::npos);
    EXPECT_NE(leaf.at("object").at("name").dump().find("Accepted leaf"), std::string::npos);
    EXPECT_EQ(archive.at("object").at("source_extension"), "preserve");
    EXPECT_EQ(leaf.at("object").at("source_extension"), "preserve");
    EXPECT_NE(archive.at("object").at("name"), before.at("object").at("name"));
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / "shared/placed_leaf.uti.json", workspace_document_limit), leaf_before);
    EXPECT_EQ(nw::server::detail::read_workspace_file(project / "shared/placed_root.uti.json", workspace_document_limit), root_before);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_EQ(store.commit_sequence(), 1);
    {
        const WorkspaceInstanceSource source{&archive, ObjectType::item};
        PreparedWorkspaceInsertions prepared;
        ViewObjectRows visuals;
        const auto tags = kernel::objects().tag_count();
        ASSERT_TRUE(prepare_workspace_placement_previews(kernel::objects(), catalog.world, root,
            "shared/areas/one.caf.json", {&source, 1}, prepared, visuals, error))
            << error;
        ASSERT_EQ(prepared.selection().size(), 1u);
        ASSERT_EQ(visuals.objects.size(), 1u);
        EXPECT_EQ(visuals.objects[0].object, prepared.selection()[0]);
        EXPECT_EQ(kernel::objects().object_count(), count + 2); // Root plus referenced leaf.
        EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
        const auto preview_handle = prepared.selection()[0];
        EXPECT_EQ(kernel::objects().components().find_spatial(preview_handle)->area, object_invalid);
        auto* native = kernel::objects().get<Item>(preview_handle);
        ASSERT_NE(native, nullptr);
        nlohmann::json native_json;
        ASSERT_TRUE(object_to_component_propset_json(native, native_json, &kernel::runtime(), SerializationProfile::instance));
        EXPECT_EQ(native_json["object"]["name"], archive["object"]["name"]);
        EXPECT_EQ(native_json["components"]["inventory"][0]["item"]["object"]["name"], leaf["object"]["name"]);
        const auto preserved = nlohmann::json::parse(prepared.operations().memberships[0].archive);
        EXPECT_EQ(preserved["object"]["source_extension"], "preserve");
        const auto visual_before = visuals;
        nlohmann::json bad;
        ASSERT_TRUE(copy_workspace_instance_archives({&source, 1}, {&bad, 1}, error)) << error;
        bad["components"]["location"]["position"] = "invalid";
        const std::array failing{source, WorkspaceInstanceSource{&bad, ObjectType::item}};
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), catalog.world, root,
            "shared/areas/one.caf.json", failing, prepared, visuals, error));
        EXPECT_EQ(prepared.selection()[0], preview_handle);
        EXPECT_EQ(visuals, visual_before);
        EXPECT_EQ(kernel::objects().object_count(), count + 2);
        EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
        const std::array repeated{source, source};
        EXPECT_FALSE(prepare_workspace_placement_previews(kernel::objects(), catalog.world, root,
            "shared/areas/one.caf.json", repeated, prepared, visuals, error));
        EXPECT_EQ(kernel::objects().object_count(), count + 2);
        auto moved = std::move(prepared);
        EXPECT_TRUE(prepared.roots().empty());
        EXPECT_TRUE(kernel::objects().valid(preview_handle));
        moved = {}; // Cancel destroys owned native roots and their descendants.
        EXPECT_FALSE(kernel::objects().valid(preview_handle));
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(kernel::objects().tag_count(), tags);
    }
    const auto accepted_sources = comparison;
    // An unrelated placed object's edit advances the host, not blueprint cuts.
    auto unrelated = edit("Area member only");
    unrelated.sequence = 2;
    const auto area_grant = grant();
    ASSERT_TRUE(accept_workspace_intents(owner, {&area_grant, 1}, {&unrelated, 1}, {&accepted, 1}, error)) << error;
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    ASSERT_TRUE(capture_workspace_placement_sources(owner, sources, comparison, error)) << error;
    EXPECT_EQ(comparison, accepted_sources);
    EXPECT_TRUE(validate_workspace_placement_sources(owner, accepted_sources, error)) << error;
    // Change only the referenced leaf after both sources are already adopted.
    request.sequence = 3;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, std::span{fields}.first(1), request.assignments, error)) << error;
    request.assignments.localized[0].desired = "Changed dependency";
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&accepted, 1}, error)) << error;
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    ASSERT_TRUE(capture_workspace_placement_sources(owner, sources, comparison, error)) << error;
    EXPECT_NE(comparison, accepted_sources);
    EXPECT_FALSE(validate_workspace_placement_sources(owner, accepted_sources, error));
    for (const auto& row : comparison.sources) {
        EXPECT_EQ(row.changed_sequence, row.document == 2 ? 3u : 1u);
    }
    const auto saved_comparison = comparison;
    const auto saved = archive;
    ++templates.generation;
    EXPECT_FALSE(compose_workspace_placement_archives(owner, templates, sources, {&archive, 1}, comparison, error));
    EXPECT_EQ(archive, saved);
    EXPECT_EQ(comparison, saved_comparison);
    --templates.generation;
    ++catalog.generation;
    EXPECT_FALSE(capture_workspace_placement_sources(owner, sources, comparison, error));
    EXPECT_EQ(comparison, saved_comparison);
    --catalog.generation;
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    ASSERT_TRUE(capture_workspace_placement_sources(owner, sources, comparison, error)) << error;
    EXPECT_NE(comparison, original); // Unadopted -> edited -> checkpointed cannot ABA.
    EXPECT_NE(comparison, saved_comparison);
    EXPECT_GT(comparison.content_revision, original.content_revision);
    EXPECT_FALSE(validate_workspace_placement_sources(owner, saved_comparison, error));
    for (const auto& row : comparison.sources) {
        EXPECT_EQ(row.root, ObjectHandle{});
        EXPECT_EQ(row.changed_sequence, 0u);
    }
}

TEST_F(WorkspaceAuthoringTest, PlacementDropWithoutPreviewHasDurableRejection)
{
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    request.kind = WorkspaceIntentKind::place_members;
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    request.drop = {1, root, {{{1, 2, 0}, {1, 0, 0}, {1, 1, 1}}}};
    const auto admitted = grant();
    const auto before = source();
    const auto count = kernel::objects().object_count();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("not granted"), error.npos);
    WorkspaceRequest key;
    ASSERT_TRUE(identify_workspace_intents({&request, 1}, {&key, 1}, error)) << error;
    WorkspaceOutcome outcome;
    ASSERT_TRUE(store.query_outcomes({&key, 1}, {&outcome, 1}, error)) << error;
    EXPECT_EQ(outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
}

TEST_F(WorkspaceAuthoringTest, DuplicateCommitsRetriesUndoesRedoesAndCheckpoints)
{
    auto request = removals();
    request.kind = WorkspaceIntentKind::duplicate_members;
    const auto before = source();
    const auto source_handle = item->handle();
    WorkspaceAreaMemberGrant target{root, source_handle};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    const auto count = kernel::objects().object_count();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    ASSERT_EQ(result.created.size(), 1u);
    const auto copy = result.created[0];
    EXPECT_NE(copy, source_handle);
    const auto* copied = kernel::objects().get<Item>(copy);
    ASSERT_NE(copied, nullptr);
    EXPECT_NE(copied->uuid, item->uuid);
    EXPECT_EQ(kernel::objects().object_count(), count + 1);
    const auto* area = kernel::objects().get<Area>(root);
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items[0]->handle(), source_handle);
    EXPECT_EQ(area->items[1]->handle(), copy);
    ASSERT_NE(kernel::objects().components().find_spatial(copy), nullptr);
    EXPECT_EQ(kernel::objects().components().find_spatial(copy)->area, root.id);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.files_sequence(), 0);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    ASSERT_EQ(entry->memberships.members.size(), 1u);
    EXPECT_FALSE(entry->memberships.members[0].before_attached);
    const auto archive = entry->memberships.members[0].archive;
    admitted.removals = {}; // Receipt retry does not allocate or reauthorize copies.
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.commit, 1);
    EXPECT_TRUE(result.created.empty());
    EXPECT_FALSE(result.history.changed);
    EXPECT_EQ(kernel::objects().object_count(), count + 1);
    target.object = copy;
    admitted.removals = {&target, 1};
    for (int64_t sequence = 2; sequence <= 3; ++sequence) {
        entry = owner.history()->find({stream.number, 1});
        request.kind = WorkspaceIntentKind::compensate;
        request.members.clear();
        request.sequence = sequence;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_TRUE(result.created.empty());
        EXPECT_TRUE(kernel::objects().valid(copy));
        EXPECT_EQ(kernel::objects().components().find_spatial(copy)->area, sequence == 2 ? object_invalid : root.id);
        ASSERT_EQ(area->items.size(), sequence == 2 ? 1u : 2u);
        EXPECT_EQ(area->items[0]->handle(), source_handle);
        if (sequence == 3) { EXPECT_EQ(area->items[1]->handle(), copy); }
        const auto view = std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; });
        ASSERT_NE(view, views.authority.roots.end());
        ASSERT_FALSE(view->area_changes.empty());
        const auto& cut = view->area_changes.back();
        if (sequence == 2) {
            EXPECT_EQ(cut.removed, std::vector<ObjectHandle>{copy});
        } else {
            ASSERT_EQ(cut.inserted.objects.size(), 1u);
            EXPECT_EQ(cut.inserted.objects[0].object, copy);
        }
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        auto expected = nlohmann::json::parse(before);
        if (sequence == 3) { expected["items"].push_back(nlohmann::json::parse(archive)); }
        EXPECT_EQ(nlohmann::json::parse(source()), expected);
    }
    EXPECT_EQ(store.commit_sequence(), 3);
    entry = owner.history()->find({stream.number, 1});
    request.sequence = 4;
    request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(kernel::objects().valid(copy));
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(copy));
    EXPECT_TRUE(kernel::objects().valid(source_handle));
    EXPECT_EQ(nlohmann::json::parse(source()), nlohmann::json::parse(before));
}

TEST_F(WorkspaceAuthoringTest, DuplicateRejectsRevokedScopeStaleCaptureAndProfilePolicy)
{
    auto request = removals();
    request.kind = WorkspaceIntentKind::duplicate_members;
    WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto count = kernel::objects().object_count();
    for (int mode = 0; mode < 4; ++mode) {
        request.sequence = mode + 1;
        admitted.removals = mode ? std::span{&target, 1} : std::span<const WorkspaceAreaMemberGrant>{};
        if (mode == 1) { ++request.members[0].version; }
        if (mode == 2) {
            --request.members[0].version;
            ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_duplicate_policy").ok());
        }
        if (mode == 3) {
            ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_duplicate_policy").ok());
            ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_insertion_policy").ok());
        }
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected) << result.outcome.diagnostic;
        EXPECT_FALSE(result.outcome.diagnostic.empty());
        EXPECT_TRUE(result.created.empty());
        EXPECT_EQ(kernel::objects().object_count(), count);
        EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
        EXPECT_EQ(owner.history()->find({stream.number, request.sequence}), nullptr);
    }
}

TEST_F(WorkspaceAuthoringTest, DuplicateSqlFailureRollsBackCopiesAndFencesTheHost)
{
    auto request = removals();
    request.kind = WorkspaceIntentKind::duplicate_members;
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    const auto before = source();
    const auto count = kernel::objects().object_count();
    const auto tags = kernel::objects().tag_count();
    sql("CREATE TRIGGER fail_duplicate BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'duplicate fixture failure'); END");
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(kernel::objects().tag_count(), tags);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_TRUE(owner.fenced());
    EXPECT_TRUE(store.fenced());
    sql("DROP TRIGGER fail_duplicate");
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().object_count(), count);
}

TEST_F(WorkspaceAuthoringTest, RemovalCommitsRetainsSubtreeRetriesAndCheckpointsThroughProductionOwner)
{
    const auto before = source();
    const auto handle = item->handle();
    const WorkspaceAreaMemberGrant target{root, handle};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    const auto request = removals();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(result.history.reference, (ObjectHistoryReference{stream.number, 1}));
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.files_sequence(), 0);
    ASSERT_NE(owner.history()->find({stream.number, 1}), nullptr);
    for (const auto& row : views.authority.roots) {
        EXPECT_EQ(std::ranges::find(row.bindings.objects, handle, &WorkspaceObjectBinding::object), row.bindings.objects.end());
    }
    admitted.removals = {}; // Exact accepted retries precede current grants/liveness.
    const auto commit = result.outcome.commit;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.commit, commit);
    EXPECT_FALSE(result.history.changed);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(kernel::objects().get<Area>(root)->membership_revisions[area_membership_index(ObjectType::item)], 2u);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    auto expected = nlohmann::json::parse(before);
    expected["items"] = nlohmann::json::array();
    EXPECT_EQ(nlohmann::json::parse(source()), expected);
    EXPECT_TRUE(kernel::objects().valid(handle));
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    EXPECT_FALSE(kernel::objects().valid(handle));
}

TEST_F(WorkspaceAuthoringTest, RemovalUndoRedoAcrossCheckpointPreservesOriginalHandle)
{
    const auto handle = item->handle();
    const WorkspaceAreaMemberGrant target{root, handle};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    auto request = removals();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    for (uint64_t sequence = 2; sequence <= 4; ++sequence) {
        const auto* entry = owner.history()->find({stream.number, 1});
        ASSERT_NE(entry, nullptr);
        request.kind = WorkspaceIntentKind::compensate;
        request.members.clear();
        request.sequence = sequence;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        const bool attached = sequence % 2 == 0;
        const auto* area = kernel::objects().get<Area>(root);
        ASSERT_EQ(area->items.size(), attached ? 1u : 0u);
        if (attached) { EXPECT_EQ(area->items.front()->handle(), handle); }
        EXPECT_TRUE(kernel::objects().valid(handle));
        const auto found = std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; });
        ASSERT_NE(found, views.authority.roots.end());
        ASSERT_FALSE(found->area_changes.empty());
        const auto& cut = found->area_changes.back();
        EXPECT_EQ(cut.sequence, store.commit_sequence());
        EXPECT_GT(cut.membership_bytes, 0u);
        if (attached) {
            ASSERT_EQ(cut.inserted.objects.size(), 1u);
            EXPECT_EQ(cut.inserted.objects[0].object, handle);
        } else {
            EXPECT_EQ(cut.removed, std::vector<ObjectHandle>{handle});
        }
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        EXPECT_EQ(nlohmann::json::parse(source())["items"].size(), attached ? 1u : 0u);
    }
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    EXPECT_TRUE(kernel::objects().valid(handle));
}

TEST_F(WorkspaceAuthoringTest, RemovalRedoRejectsAuthoredChangesAfterRestoration)
{
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    auto request = removals();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    request.sequence = 2;
    request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    auto rename = edit("Changed after restoration");
    rename.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&rename, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    const auto transition = entry->transition;
    request.sequence = 4;
    request.compensation = {{stream.number, 1}, transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("Restored subtree changed"), std::string::npos);
    EXPECT_EQ(store.commit_sequence(), 3u);
    ASSERT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.front()->handle(), target.object);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed after restoration");
    EXPECT_EQ(owner.history()->find({stream.number, 1})->transition, transition);
    EXPECT_EQ(owner.history()->find({stream.number, 1})->phase, ObjectHistoryPhase::undone);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source())["items"].size(), 1u);
    EXPECT_NE(source().find("Changed after restoration"), std::string::npos);
}

TEST_F(WorkspaceAuthoringTest, RemovalUndoProfileRejectionPreservesHistoryAndAllowsLaterRetry)
{
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    auto request = removals();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    const auto transition = entry->transition;
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    request.sequence = 2;
    request.compensation = {{stream.number, 1}, transition, entry->phase};
    ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_insertion_policy").ok());
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("Fixture insertion rejected"), std::string::npos);
    EXPECT_FALSE(owner.fenced());
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_TRUE(kernel::objects().valid(target.object));
    EXPECT_EQ(owner.history()->find({stream.number, 1})->transition, transition);
    EXPECT_EQ(owner.history()->find({stream.number, 1})->phase, ObjectHistoryPhase::applied);
    ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "toggle_insertion_policy").ok());
    request.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    ASSERT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items[0]->handle(), target.object);
}

TEST_F(WorkspaceAuthoringTest, RemovalUndoSqlFailurePreservesDetachedRootAndHistory)
{
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    auto request = removals();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    const auto before = source();
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    const auto transition = entry->transition;
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    request.sequence = 2;
    request.compensation = {{stream.number, 1}, transition, entry->phase};
    sql("CREATE TRIGGER fail_restore BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'restore fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_TRUE(owner.fenced());
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_TRUE(kernel::objects().valid(target.object));
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.commit_sequence(), 1u);
    EXPECT_EQ(owner.history()->find({stream.number, 1})->transition, transition);
    EXPECT_EQ(owner.history()->find({stream.number, 1})->phase, ObjectHistoryPhase::applied);
}

TEST_F(WorkspaceAuthoringTest, RemovalRejectsChangedSubtreeAndAcceptsFreshCapture)
{
    auto request = removals();
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    const auto rename = edit("Changed after removal capture");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&rename, 1}, {&result, 1}, error)) << error;
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(store.commit_sequence(), 1);
    request = removals();
    request.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_EQ(store.commit_sequence(), 2);
}

TEST_F(WorkspaceAuthoringTest, RemovalSqlFailurePreservesNativeMembershipHistoryAndSource)
{
    const auto before = source();
    const auto request = removals();
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    sql("CREATE TRIGGER fail_removal BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'removal fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_TRUE(kernel::objects().valid(target.object));
    EXPECT_EQ(source(), before);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringTest, RemovalCaptureUsesGrantedLatestAcceptedSubtreeWithoutCheckpointing)
{
    const auto before = source();
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    admitted.removals = {&target, 1};
    std::vector<WorkspaceMemberComparison> captured;
    ASSERT_TRUE(capture_workspace_removals(owner, admitted, {&target, 1}, captured, error)) << error;
    ASSERT_EQ(captured.size(), 1u);
    EXPECT_EQ(captured[0].area, root);
    EXPECT_EQ(captured[0].object, item->handle());
    EXPECT_EQ(captured[0].index, 0u);
    EXPECT_EQ(captured[0].version, 1u);
    EXPECT_EQ(captured[0].digest, server::detail::workspace_digest(nlohmann::json::parse(before)["items"][0].dump(4)));
    EXPECT_EQ(store.commit_sequence(), 0);
    const auto initial = captured;
    const auto request = edit("Latest accepted name");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(capture_workspace_removals(owner, admitted, {&target, 1}, captured, error)) << error;
    EXPECT_NE(captured[0].digest, initial[0].digest);
    EXPECT_EQ(captured[0].version, initial[0].version);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(store.files_sequence(), 0);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    const auto expected = server::detail::workspace_digest(nlohmann::json::parse(source())["items"][0].dump(4));
    EXPECT_EQ(captured[0].digest, expected);
    std::vector<WorkspaceMemberComparison> after_checkpoint;
    ASSERT_TRUE(capture_workspace_removals(owner, admitted, {&target, 1}, after_checkpoint, error)) << error;
    EXPECT_EQ(after_checkpoint, captured);
}

TEST_F(WorkspaceAuthoringTest, RemovalCaptureRejectsAbsentGrantsWrongParentsAndStaleEpochs)
{
    const auto before = source();
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    auto admitted = grant();
    const std::vector<WorkspaceMemberComparison> sentinel{{root, item->handle(), 77, 9, "unchanged"}};
    auto captured = sentinel;
    EXPECT_FALSE(capture_workspace_removals(owner, admitted, {&target, 1}, captured, error));
    EXPECT_EQ(captured, sentinel);
    admitted.removals = {&target, 1};
    ++admitted.world;
    EXPECT_FALSE(capture_workspace_removals(owner, admitted, {&target, 1}, captured, error));
    --admitted.world;
    auto* other = kernel::objects().make<Area>();
    ASSERT_NE(other, nullptr);
    const WorkspaceAreaMemberGrant wrong{other->handle(), item->handle()};
    admitted.removals = {&wrong, 1};
    EXPECT_FALSE(capture_workspace_removals(owner, admitted, {&wrong, 1}, captured, error));
    EXPECT_EQ(captured, sentinel);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_TRUE(kernel::objects().valid(item->handle()));
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
}

TEST_F(WorkspaceAuthoringTest, CoupledRemovalTilesCommitRetryUndoRedoWithCurrentGrants)
{
    const WorkspaceAreaMemberGrant member{root, item->handle()};
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const std::array grids{TileGridIdentity{root, 1, 1, Resref{"authoring_tiles"}}};
    auto admitted = grant();
    admitted.texts = {};
    admitted.removals = {&member, 1};
    admitted.tiles = targets;
    auto request = removals();
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids))
        << error;
    const auto baseline = request.assignments.tiles.fields[0].expected;
    request.assignments.tiles.fields[0].desired = baseline + 1;
    auto denied = admitted;
    denied.tiles = {};
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&denied, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    auto* area = kernel::objects().get<Area>(root);
    ASSERT_EQ(area->items.size(), 1u);
    EXPECT_EQ(area->tiles[0].height, baseline);
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(area->tiles[0].height, baseline + 1);
    const auto commit = store.commit_sequence();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), commit);
    const auto* entry = owner.history()->find({stream.number, 2});
    ASSERT_NE(entry, nullptr);
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    request.assignments = {};
    request.assignments.propsets = {41, 5};
    request.sequence = 3;
    request.compensation = {{stream.number, 2}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&denied, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_TRUE(area->items.empty());
    EXPECT_EQ(area->tiles[0].height, baseline + 1);
    for (int64_t sequence = 4; sequence <= 5; ++sequence) {
        entry = owner.history()->find({stream.number, 2});
        request.sequence = sequence;
        request.compensation = {{stream.number, 2}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(area->items.size(), sequence == 4 ? 1u : 0u);
        EXPECT_EQ(area->tiles[0].height, sequence == 4 ? baseline : baseline + 1);
        const auto slot = std::ranges::find(views.authority.roots, root, [](const auto& row) { return row.source.object; });
        ASSERT_NE(slot, views.authority.roots.end());
        ASSERT_FALSE(slot->area_changes.empty());
        const auto& cut = slot->area_changes.back();
        ASSERT_EQ(cut.tiles.size(), 1u);
        EXPECT_EQ(cut.tiles[0].tile.height, area->tiles[0].height);
        EXPECT_EQ(cut.removed.size(), sequence == 4 ? 0u : 1u);
        EXPECT_EQ(cut.inserted.objects.size(), sequence == 4 ? 1u : 0u);
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        const auto saved = nlohmann::json::parse(source());
        EXPECT_EQ(saved["items"].size(), area->items.size());
        EXPECT_EQ(saved["tiles"][0]["height"], area->tiles[0].height);
    }
    EXPECT_FALSE(owner.fenced());
}

TEST_F(WorkspaceAuthoringTest, CoupledRemovalPolicyAndSqlFailureNeverPublishEitherHalf)
{
    const WorkspaceAreaMemberGrant member{root, item->handle()};
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const std::array grids{TileGridIdentity{root, 1, 1, Resref{"authoring_tiles"}}};
    auto admitted = grant();
    admitted.texts = {};
    admitted.removals = {&member, 1};
    admitted.tiles = targets;
    auto request = removals();
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids))
        << error;
    const auto baseline = request.assignments.tiles.fields[0].expected;
    const auto original = source();
    request.assignments.tiles.fields[0].desired = 13;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_FALSE(owner.fenced());
    request.sequence = 2;
    request.assignments.tiles.fields[0].desired = baseline + 1;
    sql("CREATE TRIGGER fail_combined BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'combined fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_TRUE(owner.fenced());
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, baseline);
    EXPECT_EQ(owner.history()->find({stream.number, 2}), nullptr);
    EXPECT_EQ(source(), original);
}

TEST_F(WorkspaceAuthoringTest, TileCapturesCommitRetryUndoRedoAndCheckpointThroughComposedOwner)
{
    const auto source_json = nlohmann::json::parse(source());
    const nlohmann::json initial_summary = {{"width", source_json.at("width")}, {"height", source_json.at("height")},
        {"tileset", source_json.at("tileset")}, {"tiles", source_json.at("tiles")}};
    const auto initial_bytes = initial_summary.dump();
    const auto map_id = static_cast<uint32_t>(catalog.resources.size() + 1);
    catalog.resources.push_back({map_id, static_cast<uint32_t>(initial_bytes.size()), ResourceType::caf,
        catalog.resources.front().path + ".tiles", "Map", "tiles", false});
    CatalogSource map_source;
    map_source.derived = initial_bytes;
    catalog.sources.push_back(std::move(map_source));
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const std::array grids{TileGridIdentity{root, 1, 1, Resref{"authoring_tiles"}}};
    auto admitted = grant();
    admitted.texts = {};
    admitted.tiles = targets;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids))
        << error;
    const auto before = request.assignments;
    auto denied = admitted;
    denied.tiles = {};
    EXPECT_FALSE(capture_workspace_assignments(owner, denied, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids));
    EXPECT_EQ(request.assignments.tiles, before.tiles);
    const auto original = source();
    const auto baseline = before.tiles.fields[0].expected;
    request.assignments.tiles.fields[0].desired = baseline + 1;
    const auto slot = std::ranges::find(views.authority.roots, root, [](const auto& row) { return row.source.object; });
    ASSERT_NE(slot, views.authority.roots.end());
    const auto revision = slot->source.revision;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, baseline + 1);
    EXPECT_GT(slot->source.revision, revision);
    ASSERT_EQ(slot->area_changes.size(), 1u);
    EXPECT_EQ(slot->area_changes.back().count, 0u);
    ASSERT_EQ(slot->area_changes.back().tiles.size(), 1u);
    EXPECT_EQ(slot->area_changes.back().tiles[0].index, 0u);
    EXPECT_EQ(slot->area_changes.back().tiles[0].tile, kernel::objects().get<Area>(root)->tiles[0]);
    EXPECT_EQ(slot->area_changes.back().sequence, static_cast<uint64_t>(store.commit_sequence()));
    EXPECT_EQ(source(), original);
    EXPECT_EQ(catalog.sources[map_id - 1].derived, initial_bytes);
    const auto sequence = store.commit_sequence();
    WorkspaceAuthoringResult retried;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&retried, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), sequence);
    EXPECT_EQ(slot->area_changes.size(), 1u);
    EXPECT_EQ(retried.outcome.commit, result.outcome.commit);
    for (int64_t action = 2; action <= 3; ++action) {
        WorkspaceIntent compensate;
        compensate.store_token = store.token();
        compensate.stream = stream.number;
        compensate.sequence = action;
        compensate.kind = WorkspaceIntentKind::compensate;
        compensate.assignments.propsets = {41, 5};
        compensate.compensation = {result.history.reference, result.history.transition, result.history.phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&compensate, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, baseline + (action == 3 ? 1 : 0));
        ASSERT_EQ(slot->area_changes.size(), static_cast<size_t>(action));
        const auto& cut = slot->area_changes.back();
        EXPECT_EQ(cut.baseline, slot->area_changes[static_cast<size_t>(action - 2)].sequence);
        EXPECT_EQ(cut.sequence, static_cast<uint64_t>(store.commit_sequence()));
        ASSERT_EQ(cut.tiles.size(), 1u);
        EXPECT_EQ(cut.tiles[0].tile, kernel::objects().get<Area>(root)->tiles[0]);
    }
    WorkspaceCheckpointStatus checkpoint_status;
    const auto files_before_summary = store.files_sequence();
    const auto catalog_before_summary = catalog.content_revision;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, checkpoint_status, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_tile_summary_interval_ms - 1, checkpoint_status, error)) << error;
    EXPECT_EQ(catalog.sources[map_id - 1].derived, initial_bytes);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_tile_summary_interval_ms, checkpoint_status, error)) << error;
    EXPECT_EQ(checkpoint_status, WorkspaceCheckpointStatus::waiting);
    EXPECT_EQ(catalog.content_revision, catalog_before_summary + 1);
    EXPECT_EQ(source(), original);
    EXPECT_EQ(store.files_sequence(), files_before_summary);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_tile_summary_interval_ms * 2, checkpoint_status, error)) << error;
    EXPECT_EQ(catalog.content_revision, catalog_before_summary + 1); // No repeated publication without edits.
    auto expected = nlohmann::json::parse(original);
    expected["tiles"][0]["height"] = baseline + 1;
    const auto updated_summary = nlohmann::json::parse(catalog.sources[map_id - 1].derived);
    EXPECT_EQ(updated_summary.at("tiles"), expected.at("tiles"));
    EXPECT_EQ(updated_summary.size(), 4u); // No authored object graph in the thumbnail source.
    EXPECT_EQ(catalog.resources[map_id - 1].size, catalog.sources[map_id - 1].derived.size());
    BrowserMessage map_request;
    map_request.kind = BrowserMessageKind::resources_request;
    map_request.world = catalog.world;
    map_request.generation = catalog.generation;
    map_request.content_revision = catalog.content_revision;
    map_request.request = 1;
    map_request.resources = {{map_id, 0}};
    BrowserMessage map_reply;
    ASSERT_TRUE(serve_browser_requests(catalog, {&map_request, 1}, {&map_reply, 1}, error)) << error;
    ASSERT_EQ(map_reply.chunks.size(), 1u);
    EXPECT_EQ(nlohmann::json::parse(map_reply.chunks[0].bytes), updated_summary);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source()), expected);
    EXPECT_EQ(nlohmann::json::parse(catalog.sources[map_id - 1].derived), updated_summary);
    EXPECT_EQ(store.files_sequence(), store.commit_sequence());
    request.sequence = 4;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids))
        << error;
    request.assignments.tiles.fields[0].desired = 13;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, baseline + 1);
    EXPECT_EQ(nlohmann::json::parse(source()), expected);
    EXPECT_EQ(slot->area_changes.size(), 3u); // Rejection adds no publication.
    for (int64_t next = 5; next <= 14; ++next) {
        request.sequence = next;
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
            {}, {}, {}, {}, targets, grids))
            << error;
        auto& field = request.assignments.tiles.fields[0];
        field.desired = field.expected == baseline ? baseline + 1 : baseline;
        const auto prev_sequence = slot->area_changes.back().sequence;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_EQ(slot->area_changes.size(), std::min(static_cast<size_t>(next - 1), view_area_cuts_limit));
        const auto& cut = slot->area_changes.back();
        EXPECT_EQ(cut.baseline, prev_sequence);
        EXPECT_EQ(cut.sequence, static_cast<uint64_t>(store.commit_sequence()));
        ASSERT_EQ(cut.tiles.size(), 1u);
        EXPECT_EQ(cut.tiles[0].tile, kernel::objects().get<Area>(root)->tiles[0]);
        for (size_t i = 1; i < slot->area_changes.size(); ++i) {
            EXPECT_EQ(slot->area_changes[i].baseline, slot->area_changes[i - 1].sequence);
        }
    }
}

class WorkspaceTileSummaryCost : public WorkspaceAuthoringTest, public ::testing::WithParamInterface<int32_t> {
protected:
    int32_t grid_width() const override { return GetParam(); }
};

TEST_P(WorkspaceTileSummaryCost, MeasuresCoalescedSummaryPublication)
{
    const auto original = source();
    const auto source_json = nlohmann::json::parse(original);
    const nlohmann::json summary = {{"width", source_json.at("width")}, {"height", source_json.at("height")},
        {"tileset", source_json.at("tileset")}, {"tiles", source_json.at("tiles")}};
    const auto bytes = summary.dump();
    const auto id = static_cast<uint32_t>(catalog.resources.size() + 1);
    catalog.resources.push_back({id, static_cast<uint32_t>(bytes.size()), ResourceType::caf,
        catalog.resources.front().path + ".tiles", "Map", "tiles", false});
    CatalogSource map;
    map.derived = bytes;
    catalog.sources.push_back(std::move(map));
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const std::array grids{TileGridIdentity{root, grid_width(), grid_width(), Resref{"authoring_tiles"}}};
    auto admitted = grant();
    admitted.texts = {};
    admitted.tiles = targets;
    std::vector<int64_t> elapsed;
    uint64_t tick = 0;
    for (int64_t sample = 1; sample <= 10; ++sample) {
        WorkspaceIntent request;
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = sample;
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
            {}, {}, {}, {}, targets, grids))
            << error;
        request.assignments.tiles.fields[0].desired = static_cast<int32_t>(sample % 2);
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        WorkspaceCheckpointStatus status;
        ASSERT_TRUE(maintain_workspace_checkpoints(owner, tick, status, error)) << error;
        tick += workspace_tile_summary_interval_ms;
        const auto revision = catalog.content_revision;
        const auto began = std::chrono::steady_clock::now();
        const bool published = maintain_workspace_checkpoints(owner, tick, status, error);
        const auto micros = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - began).count();
        ASSERT_TRUE(published) << error;
        ASSERT_EQ(catalog.content_revision, revision + 1);
        ASSERT_EQ(status, WorkspaceCheckpointStatus::waiting);
        elapsed.push_back(micros);
    }
    EXPECT_EQ(source(), original);
    std::ranges::sort(elapsed);
    RecordProperty("grid_cells", grid_width() * grid_width());
    RecordProperty("summary_bytes", std::to_string(catalog.sources[id - 1].derived.size()));
    RecordProperty("publication_min_us", std::to_string(elapsed.front()));
    RecordProperty("publication_median_us", std::to_string(elapsed[elapsed.size() / 2]));
    RecordProperty("publication_max_us", std::to_string(elapsed.back()));
}

INSTANTIATE_TEST_SUITE_P(GridSizes, WorkspaceTileSummaryCost, ::testing::Values(8, 32, 128));

TEST_F(WorkspaceAuthoringTest, TileSqlFailurePreservesNativeRowsAndRetainedHistory)
{
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const std::array grids{TileGridIdentity{root, 1, 1, Resref{"authoring_tiles"}}};
    auto admitted = grant();
    admitted.texts = {};
    admitted.tiles = targets;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error,
        {}, {}, {}, {}, targets, grids))
        << error;
    const auto before = kernel::objects().get<Area>(root)->tiles[0];
    request.assignments.tiles.fields[0].desired = before.height + 1;
    const auto original = source();
    sql("CREATE TRIGGER fail_accept BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0], before);
    EXPECT_EQ(source(), original);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    for (const auto& row : views.authority.roots) {
        EXPECT_TRUE(row.area_changes.empty());
    }
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringTest, EditCheckpointUndoAndDuplicateUseComposedOwner)
{
    auto admitted = grant();
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, selections, request.assignments, error)) << error;
    ASSERT_EQ(request.assignments.localized.size(), 1u);
    request.assignments.localized[0].desired = "Changed";
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed");
    EXPECT_GT(store.commit_sequence(), store.files_sequence());
    const auto cut = store.commit_sequence();
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(store.files_sequence(), cut);
    {
        std::ifstream file{project / "shared/areas/one.caf.json"};
        const std::string bytes{std::istreambuf_iterator<char>{file}, {}};
        EXPECT_NE(bytes.find("Changed"), std::string::npos);
    }
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
}
TEST_F(WorkspaceAuthoringTest, StaleUndoSelectionHasDurableRejectionAndLaterUndoSucceeds)
{
    auto admitted = grant();
    auto request = edit("Changed");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, ObjectHistoryPhase::undone};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto diagnostic = result.outcome.diagnostic;
    EXPECT_FALSE(diagnostic.empty());
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(result.outcome.diagnostic, diagnostic);
    undo.sequence = 3;
    undo.compensation.phase = entry->phase;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
}

TEST_F(WorkspaceAuthoringTest, DiscardingAppliedHistoryIsDurablyRejected)
{
    auto admitted = grant();
    auto request = edit("Changed");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    request = edit("Another");
    request.sequence = 2;
    request.discards = {{stream.number, 1}};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_NE(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed");
}

TEST_F(WorkspaceAuthoringTest, StaleTextVersionIsDurablyRejectedAndFreshCaptureSucceeds)
{
    auto admitted = grant();
    auto first = edit("First");
    auto stale = edit("Stale");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&first, 1}, {&result, 1}, error)) << error;
    stale.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&stale, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto diagnostic = result.outcome.diagnostic;
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "First");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&stale, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(result.outcome.diagnostic, diagnostic);
    auto fresh = edit("Fresh");
    fresh.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&fresh, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Fresh");
}

TEST_F(WorkspaceAuthoringTest, MissingClientGrantRejectsButMalformedHostGrantDoesNotConsume)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const std::array malformed{selections[0], selections[0]};
    admitted.texts = malformed;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(store.commit_sequence(), 0);
    admitted = grant();
    admitted.texts = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    admitted = grant();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed");
}

TEST_F(WorkspaceAuthoringTest, NativeTextChangeConflictsEvenWhenLogicalVersionMatches)
{
    auto admitted = grant();
    auto request = edit("Requested");
    WorkspaceAuthoringResult result;
    item->name.add(LanguageID::english, "Native change");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto diagnostic = result.outcome.diagnostic;
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Native change");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(result.outcome.diagnostic, diagnostic);
    // Restore this deliberately out-of-band fixture write before teardown.
    item->name.add(LanguageID::english, "Initial");
}

TEST_F(WorkspaceAuthoringTest, NewEditForEvictedTargetGetsDurableConflictReceipt)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto handle = item->handle();
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    ASSERT_FALSE(kernel::objects().valid(handle));
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto diagnostic = result.outcome.diagnostic;
    EXPECT_EQ(store.commit_sequence(), 0);
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(result.outcome.diagnostic, diagnostic);
    EXPECT_FALSE(owner.fenced());
}

class WorkspaceAuthoringBootstrap : public WorkspaceAuthoringTest {
protected:
    bool existing_uuid() const override { return false; }
};

TEST_F(WorkspaceAuthoringBootstrap, MissingUuidIsDurableBeforeCompactEditAndStaysStable)
{
    ASSERT_TRUE(item->uuid.is_nil());
    const auto before = source();
    const auto handle = item->handle();
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_FALSE(item->uuid.is_nil());
    const auto identity = item->uuid;
    EXPECT_EQ(item->handle(), handle);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_NE(source(), before);
    EXPECT_EQ(source().find("Changed"), std::string::npos);
    EXPECT_NE(source().find(uuids::to_string(identity)), std::string::npos);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(item->uuid, identity);
    EXPECT_NE(source().find("Changed"), std::string::npos);
    EXPECT_EQ(owner.history()->streams().size(), 1u);
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), 2);
}

TEST_F(WorkspaceAuthoringBootstrap, NoopDoesNotBootstrapOrRewriteSource)
{
    const auto before = source();
    auto request = edit("Initial");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(item->uuid.is_nil());
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(source(), before);
}

TEST_F(WorkspaceAuthoringTest, SourceDriftRejectsBeforeNativeOrDurableEdit)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto before = source();
    write(project / "shared/areas/one.caf.json", before + " ");
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_FALSE(owner.fenced());
    write(project / "shared/areas/one.caf.json", before);
}

TEST_F(WorkspaceAuthoringTest, DuplicateSurvivesEvictionButCannotCrossTrustedStream)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    const auto handle = item->handle();
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    ASSERT_FALSE(kernel::objects().valid(handle));
    auto foreign = admitted;
    ++foreign.stream;
    EXPECT_FALSE(accept_workspace_intents(owner, {&foreign, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_NE(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 1);
    ASSERT_TRUE(maintain_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
}
TEST_F(WorkspaceAuthoringTest, CompactSqlFailurePreservesNativeValuesAndSource)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto before = source();
    const auto identity = item->uuid;
    sql("CREATE TRIGGER fail_accept BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_EQ(item->uuid, identity);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringBootstrap, BootstrapSqlFailureDoesNotPublishUuidOrEdit)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto before = source();
    sql("CREATE TRIGGER fail_bootstrap BEFORE INSERT ON pending_files BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_TRUE(item->uuid.is_nil());
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_EQ(source(), before);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringTest, CheckpointSqlFailurePreservesAcceptedEditForRecovery)
{
    auto request = edit("Changed");
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    const auto before = source();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    sql("CREATE TRIGGER fail_checkpoint BEFORE INSERT ON pending_files BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceCheckpointStatus status;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    EXPECT_FALSE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error));
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Changed");
    EXPECT_EQ(source(), before);
    EXPECT_TRUE(owner.fenced());
    EXPECT_NE(owner.history()->find({stream.number, 1}), nullptr);
}
class WorkspaceAuthoringConnected : public WorkspaceAuthoringTest {
protected:
    World world;
    std::array<HSteamNetConnection, 3> clients{};
    void SetUp() override
    {
        WorkspaceAuthoringTest::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(initialize_world(world, 41, 3));
        AccessToken credential{};
        credential.fill(0x11);
        const auto seed = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        for (uint32_t i = 0; i < 64; ++i) {
            const auto port = static_cast<uint16_t>(20000 + (seed + uint64_t{i} * 1009) % 29000);
            if (open_browser_transport(transport, world, credential, catalog, port, error, {}, {})) { break; }
        }
        ASSERT_NE(transport.sockets, nullptr) << error;
        ASSERT_TRUE(attach_workspace_transport(transport, store, std::string(64, 'b'), error)) << error;
        ASSERT_TRUE(attach_catalog_views(transport, views, catalog, error)) << error;
        // Fixture owns a resident viewer pin; networking below exercises catalog
        // publication independently of opening a presentation subscription.
        for (auto& row : views.authority.roots) {
            if (row.source.object == root) { ++row.pins; }
        }
    }
    void TearDown() override
    {
        if (transport.sockets) {
            for (auto client : clients) {
                if (client != k_HSteamNetConnection_Invalid) { transport.sockets->CloseConnection(client, 0, "Test complete", false); }
            }
        }
        close_transport(transport);
        for (auto& row : views.authority.roots) {
            row.pins = 0;
        }
        WorkspaceAuthoringTest::TearDown();
    }
    void pump()
    {
        TransportStats stats;
        EXPECT_TRUE(pump_transport(transport, stats));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void send_wire(size_t client, std::string_view bytes)
    {
        ASSERT_EQ(transport.sockets->SendMessageToConnection(clients[client], bytes.data(), static_cast<uint32_t>(bytes.size()),
                      k_nSteamNetworkingSend_ReliableNoNagle, nullptr),
            k_EResultOK);
    }
    void send(size_t client, const BrowserMessage& request)
    {
        std::string wire;
        ASSERT_TRUE(encode_browser_messages(std::span{&request, 1}, std::span{&wire, 1}));
        send_wire(client, wire);
    }
    std::string receive_wire(size_t client)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        do {
            pump();
            SteamNetworkingMessage_t* message = nullptr;
            if (transport.sockets->ReceiveMessagesOnConnection(clients[client], &message, 1) == 1) {
                std::string bytes{static_cast<const char*>(message->m_pData), static_cast<size_t>(message->m_cbSize)};
                message->Release();
                return bytes;
            }
        } while (std::chrono::steady_clock::now() < deadline);
        ADD_FAILURE() << "Timed out waiting for browser response";
        return {};
    }
    BrowserMessage receive(size_t client)
    {
        const auto wire = receive_wire(client);
        const std::string_view input{wire};
        BrowserMessage result;
        EXPECT_TRUE(decode_browser_messages(std::span{&input, 1}, std::span{&result, 1})) << wire;
        return result;
    }
    BrowserMessage connect(size_t client)
    {
        SteamNetworkingIPAddr address;
        address.SetIPv4(0x7f000001, transport.port);
        clients[client] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
        EXPECT_NE(clients[client], k_HSteamNetConnection_Invalid);
        send_wire(client, nlohmann::json{{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}}.dump());
        EXPECT_EQ(nlohmann::json::parse(receive_wire(client))["kind"], "module_dependencies");
        send_wire(client, nlohmann::json{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "41"}}.dump());
        const auto result = receive(client);
        EXPECT_EQ(result.kind, BrowserMessageKind::ready);
        return result;
    }
    BrowserMessage resources(uint64_t request, uint64_t revision, uint32_t offset = 0)
    {
        return {.kind = BrowserMessageKind::resources_request, .world = catalog.world, .generation = catalog.generation, .request = request, .resources = {{1, offset}}, .content_revision = revision};
    }
    void ack(size_t client, uint64_t revision)
    {
        send(client, {.kind = BrowserMessageKind::revision_ack, .world = catalog.world, .generation = catalog.generation, .content_revision = revision});
    }
    void await_barrier()
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (browser_publication_pending(transport) && std::chrono::steady_clock::now() < deadline) {
            pump();
        }
        ASSERT_FALSE(browser_publication_pending(transport));
    }
};

class WorkspaceAuthoringPeer : public WorkspaceAuthoringConnected {
protected:
    void check_membership_updates(bool duplicate);
    void SetUp() override
    {
        WorkspaceAuthoringConnected::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        ASSERT_TRUE(attach_workspace_authoring(transport, owner, error)) << error;
    }
    WorkspaceStreamMessage open_stream(size_t client)
    {
        WorkspaceStreamMessage request;
        std::string encoded;
        EXPECT_TRUE(encode_workspace_streams({&request, 1}, {&encoded, 1}));
        send_wire(client, encoded);
        auto received = receive_wire(client);
        std::string_view wire = received;
        WorkspaceReady ready;
        EXPECT_TRUE(decode_workspace_readiness({&wire, 1}, {&ready, 1}));
        request.kind = WorkspaceStreamKind::open;
        request.context = ready.context;
        EXPECT_TRUE(encode_workspace_streams({&request, 1}, {&encoded, 1}));
        send_wire(client, encoded);
        received = receive_wire(client);
        wire = received;
        WorkspaceStreamMessage opened;
        EXPECT_TRUE(decode_workspace_streams({&wire, 1}, {&opened, 1}));
        EXPECT_EQ(opened.status, WorkspaceStreamStatus::ok);
        EXPECT_EQ(opened.kind, WorkspaceStreamKind::opened);
        return opened;
    }
    uint32_t peer(int64_t number)
    {
        const auto found = std::ranges::find(transport.connections, number, &Connection::workspace_stream);
        return found == transport.connections.end() ? UINT32_MAX : uint32_t(found - transport.connections.begin());
    }
    void permit(int64_t number, std::span<const TextFieldSelection> fields)
    {
        const auto index = peer(number);
        const WorkspaceAuthoringGrant granted{number, 41, 5, {}, fields};
        ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&granted, 1}, error)) << error;
    }
    std::string transmit(size_t client, const WorkspaceIntent& input)
    {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_intents({&input, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        return receive_wire(client);
    }
    WorkspaceOutcomeReply outcome(size_t client, const WorkspaceIntent& input)
    {
        const auto bytes = transmit(client, input);
        const std::string_view wire = bytes;
        WorkspaceOutcomeReply reply;
        EXPECT_TRUE(decode_workspace_outcomes({&wire, 1}, {&reply, 1})) << bytes;
        EXPECT_EQ(reply.request.stream, input.stream);
        EXPECT_EQ(reply.request.sequence, input.sequence);
        return reply;
    }
};

class WorkspacePlacementPeer : public WorkspaceAuthoringPeer {
    bool placement_blueprints() const override { return true; }
};

TEST_F(WorkspacePlacementPeer, ResourceRecordsRequireCurrentPeerScopeAndReplayAfterRevocation)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    auto& connection = transport.connections[peer(first.stream)];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views | read_toolset_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;

    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const auto& actions = views.authority.propset_bindings.manifest().resource_preparations;
    ASSERT_EQ(actions.size(), 1u);
    EXPECT_EQ(actions[0].name, "append_source");
    EXPECT_EQ(actions[0].schema, selected.schema);
    EXPECT_EQ(actions[0].field, selected.field);
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceCaptureQuery query{1, 41, 5};
    query.records = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.records.fields.size(), 1u);
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = second.stream;
    input.sequence = 1;
    input.kind = WorkspaceIntentKind::resource_records;
    input.assignments.propsets.world = 41;
    input.assignments.propsets.generation = 5;
    input.resource_records = {{selected, initial.assignments.records.fields[0].version, "append_source", 0, 2}};
    input.resources = {{"placed_root", uint32_t(ResourceType::uti)}, {"placed_root", uint32_t(ResourceType::uti)}};
    const auto count = kernel::objects().object_count();
    EXPECT_EQ(outcome(1, input).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    input.stream = first.stream;
    EXPECT_EQ(nlohmann::json::parse(transmit(1, input))["status"], "forbidden");
    const auto accepted = outcome(0, input);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(store.commit_sequence(), 1u);

    // Close the fixture's installed scope; cached field grants must not authorize new work.
    connection.subscriptions.rows.clear();
    --views.authority.roots[slot].pins;
    ASSERT_FALSE(connection.authoring_fields.records.empty());
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    const auto replay = outcome(0, input);
    EXPECT_EQ(replay.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(replay.outcome.commit, accepted.outcome.commit);
    input.sequence = 2;
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 1u);
    EXPECT_EQ(kernel::objects().object_count(), count);
    auto granted = grant();
    granted.records = {&selected, 1};
    ObjectAssignmentBatch values;
    ASSERT_TRUE(capture_workspace_assignments(owner, granted, {}, {}, values, error,
        {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1}))
        << error;
    ASSERT_EQ(values.records.fields.size(), 1u);
    EXPECT_EQ(values.records.fields[0].expected.integers, (std::vector<int32_t>{0, 0}));
}

TEST_F(WorkspacePlacementPeer, ReceivedDropUsesOwnPreviewAndReturnsCreationHint)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto index = peer(first.stream);
    auto& connection = transport.connections[index];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views | read_toolset_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    const auto count = kernel::objects().object_count();
    const auto sequence = store.commit_sequence();
    WorkspaceCaptureQuery query{7, 41, 5};
    query.preview_area = root;
    query.preview_sources = {{"placed_root", ResourceType::uti}};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto ready = capture(0);
    ASSERT_EQ(ready.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(ready.preview_area, root);
    ASSERT_TRUE(connection.placement_preview);
    const auto detached = connection.placement_preview->value.objects.selection()[0];
    EXPECT_EQ(kernel::objects().object_count(), count + 2);
    ViewTransferKey key{ViewKind::object_visuals, {41, query.request, ready.preview_sequence}};
    ViewReceiveState receiver;
    ASSERT_TRUE(expect_view_receives({&key, 1}, {&receiver, 1}, 1, error)) << error;
    ViewSnapshot installed;
    ViewTransferStatus status;
    for (size_t step = 0; step < 1024; ++step) {
        const auto bytes = receive_wire(0);
        const std::string_view wire = bytes;
        ViewTransferMessage part;
        ASSERT_TRUE(decode_view_transfers({&wire, 1}, {&part, 1}, error)) << bytes << error;
        ASSERT_TRUE(receive_view_parts({&receiver, 1}, {&part, 1}, {&installed, 1}, {&status, 1}, 1));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ViewTransferMessage request;
        ASSERT_TRUE(next_view_requests({&receiver, 1}, {&request, 1}, {&status, 1}, 1));
        std::string encoded;
        ASSERT_TRUE(encode_view_transfers({&request, 1}, {&encoded, 1}, error)) << error;
        send_wire(0, encoded);
        if (receiver.phase == ViewTransferPhase::complete) { break; }
    }
    ASSERT_EQ(receiver.phase, ViewTransferPhase::complete);
    ASSERT_TRUE(std::holds_alternative<ObjectVisualSnapshot>(installed));
    const auto& visual = std::get<ObjectVisualSnapshot>(installed);
    EXPECT_EQ(visual.scope, root);
    ASSERT_EQ(visual.view.objects.size(), 1u);
    EXPECT_EQ(visual.view.objects[0].object, detached);
    // Ordered capture response fences processing of the final transfer ACK.
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(connection.view_send.phase, ViewTransferPhase::complete);
    ASSERT_TRUE(connection.placement_preview);
    ASSERT_EQ(connection.subscriptions.rows.size(), 1u);
    EXPECT_EQ(connection.subscriptions.rows[0].phase, ViewInterestPhase::live);
    EXPECT_EQ(connection.subscriptions.rows[0].accepted.key, subscription.accepted.key);
    WorkspaceIntent drop;
    drop.store_token = store.token();
    drop.stream = second.stream;
    drop.sequence = 1;
    drop.kind = WorkspaceIntentKind::place_members;
    drop.assignments.propsets.world = 41;
    drop.assignments.propsets.generation = 5;
    drop.drop = {query.request, root, {{{2, 3, 0}, {1, 0, 0}, {1, 1, 1}}}};
    EXPECT_EQ(outcome(1, drop).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_TRUE(connection.placement_preview);
    drop.stream = first.stream;
    const auto accepted = outcome(0, drop);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    ASSERT_TRUE(accepted.created.has_value());
    EXPECT_EQ(accepted.created->area, root);
    EXPECT_EQ(accepted.created->objects, std::vector<ObjectHandle>{detached});
    EXPECT_FALSE(connection.placement_preview);
    EXPECT_TRUE(connection.view_send.phase == ViewTransferPhase::idle || connection.view_send.begin.key.kind != ViewKind::object_visuals);
    EXPECT_EQ(kernel::objects().object_count(), count + 2);
    EXPECT_GT(store.commit_sequence(), sequence);
    const auto* area = kernel::objects().get<Area>(root);
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items[1]->handle(), detached);
    EXPECT_EQ(kernel::objects().components().find_spatial(detached)->position, drop.drop.poses[0].position);
}

TEST_F(WorkspacePlacementPeer, ReceivedPreviewTransfersWithoutInstallingMembersAndCancelsAfterCompletion)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    open_stream(1);
    const auto index = peer(first.stream);
    auto& connection = transport.connections[index];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views | read_toolset_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    const auto count = kernel::objects().object_count();
    const auto sequence = store.commit_sequence();
    WorkspaceCaptureQuery query{7, 41, 5};
    query.preview_area = root;
    query.preview_sources = {{"placed_root", ResourceType::uti}};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(kernel::objects().object_count(), count);
    const auto ready = capture(0);
    ASSERT_EQ(ready.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(ready.preview_area, root);
    ASSERT_TRUE(connection.placement_preview);
    const auto detached = connection.placement_preview->value.objects.selection()[0];
    EXPECT_EQ(kernel::objects().object_count(), count + 2);
    ViewTransferKey key{ViewKind::object_visuals, {41, query.request, ready.preview_sequence}};
    ViewReceiveState receiver;
    ASSERT_TRUE(expect_view_receives({&key, 1}, {&receiver, 1}, 1, error)) << error;
    ViewSnapshot installed;
    ViewTransferStatus status;
    for (size_t step = 0; step < 1024; ++step) {
        const auto bytes = receive_wire(0);
        const std::string_view wire = bytes;
        ViewTransferMessage part;
        ASSERT_TRUE(decode_view_transfers({&wire, 1}, {&part, 1}, error)) << bytes << error;
        ASSERT_TRUE(receive_view_parts({&receiver, 1}, {&part, 1}, {&installed, 1}, {&status, 1}, 1));
        ASSERT_TRUE(status == ViewTransferStatus::ok || status == ViewTransferStatus::complete);
        ViewTransferMessage request;
        ASSERT_TRUE(next_view_requests({&receiver, 1}, {&request, 1}, {&status, 1}, 1));
        std::string encoded;
        ASSERT_TRUE(encode_view_transfers({&request, 1}, {&encoded, 1}, error)) << error;
        send_wire(0, encoded);
        if (receiver.phase == ViewTransferPhase::complete) { break; }
    }
    ASSERT_EQ(receiver.phase, ViewTransferPhase::complete);
    ASSERT_TRUE(std::holds_alternative<ObjectVisualSnapshot>(installed));
    const auto& visual = std::get<ObjectVisualSnapshot>(installed);
    EXPECT_EQ(visual.scope, root);
    ASSERT_EQ(visual.view.objects.size(), 1u);
    EXPECT_EQ(visual.view.objects[0].object, detached);
    // Ordered capture response fences processing of the final transfer ACK.
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(connection.view_send.phase, ViewTransferPhase::complete);
    ASSERT_TRUE(connection.placement_preview);
    ASSERT_EQ(connection.subscriptions.rows.size(), 1u);
    EXPECT_EQ(connection.subscriptions.rows[0].phase, ViewInterestPhase::live);
    EXPECT_EQ(connection.subscriptions.rows[0].accepted.key, subscription.accepted.key);
    const auto cancel = [&](uint64_t request) {
        ViewTransferMessage message;
        message.op = ViewTransferOp::cancel;
        message.total = connection.view_send.begin.total;
        message.key = key;
        message.key.context.subscription = request;
        std::string encoded;
        EXPECT_TRUE(encode_view_transfers({&message, 1}, {&encoded, 1}, error)) << error;
        send_wire(0, encoded);
    };
    cancel(query.request + 1);
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(kernel::objects().valid(detached));
    cancel(query.request);
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_FALSE(connection.placement_preview);
    EXPECT_FALSE(kernel::objects().valid(detached));
    EXPECT_EQ(kernel::objects().object_count(), count);
    EXPECT_EQ(store.commit_sequence(), sequence);
    ASSERT_EQ(connection.subscriptions.rows.size(), 1u);
    EXPECT_EQ(connection.subscriptions.rows[0].phase, ViewInterestPhase::live);
}

TEST_F(WorkspaceAuthoringPeer, TileCaptureCommitRetryUndoAndRevocationUseExactPeerGrants)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    open_stream(1);
    const std::array targets{TileFieldTarget{root, 0, 1}};
    const auto index = peer(first.stream);
    WorkspaceAuthoringGrant admitted{first.stream, 41, 5};
    admitted.tiles = targets;
    ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&admitted, 1}, error)) << error;
    WorkspaceCaptureQuery query;
    query.request = 1;
    query.world = 41;
    query.generation = 5;
    query.tile_grids = {{root, 1, 1, Resref{"authoring_tiles"}}};
    query.tiles.assign(targets.begin(), targets.end());
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    const auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.assignments.tiles.fields.size(), 1u);
    const auto original = source();
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = first.stream;
    request.sequence = 1;
    request.assignments = baseline.assignments;
    ++request.assignments.tiles.fields[0].desired;
    const auto accepted = outcome(0, request);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    EXPECT_EQ(outcome(0, request).outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(source(), original);
    const auto updated = capture(0);
    ASSERT_EQ(updated.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(updated.assignments.tiles.fields[0].expected, request.assignments.tiles.fields[0].desired);
    EXPECT_GT(updated.assignments.tiles.fields[0].version, baseline.assignments.tiles.fields[0].version);
    admitted.tiles = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&admitted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets = {41, 5};
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    admitted.tiles = targets;
    ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&admitted, 1}, error)) << error;
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, baseline.assignments.tiles.fields[0].expected);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source()), nlohmann::json::parse(original));
}

TEST_F(WorkspaceAuthoringPeer, RealClientPumpCapturesEditsAcknowledgesAndReconcilesDisconnect)
{
    using namespace nw::toolset;
    struct Client {
        BrowserConnection connection;
        BrowserSession session;
        ~Client()
        {
            close_browser_connection(connection);
            close_browser_session(session);
        }
    } client;
    const auto metadata = project / "shared/module.ifo.json";
    catalog.resources.push_back({2, uint32_t(fs::file_size(metadata)), ResourceType::ifo, "shared/module.ifo.json", "Module", "json", true});
    catalog.sources.push_back({metadata, fs::last_write_time(metadata)});
    AccessToken credential{};
    credential.fill(0x11);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto step = [&] {
        pump();
        EXPECT_TRUE(pump_browser_connection(client.connection, client.session)) << client.session.diagnostic;
    };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            step();
        }
        EXPECT_TRUE(done()) << client.session.diagnostic << " " << client.connection.authoring.diagnostic;
    };
    const auto connect_client = [&] {
        EXPECT_TRUE(start_browser_session(client.session, project / "client-cache", error)) << error;
        EXPECT_TRUE(connect_browser(client.connection, client.session, transport.port, credential, error)) << error;
        await([&] { return client.session.phase == BrowserPhase::finalize; });
        // Network/control acceptance only; this fixture does not mount minimal
        // module metadata or initialize graphics/resource presentation consumers.
        client.session.phase = BrowserPhase::ready;
    };
    connect_client();
    auto& authoring = client.connection.authoring;
    ASSERT_EQ(authoring.phase, BrowserAuthoringPhase::disabled);
    ASSERT_TRUE(begin_browser_authoring(authoring, 41, 5, now(), error)) << error;
    await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
    const auto stream_number = authoring.stream;
    ASSERT_GT(stream_number, 0);
    ASSERT_NO_FATAL_FAILURE(permit(stream_number, selections));
    const auto capture = [&] {
        WorkspaceCaptureQuery query{0, 0, 0, {}, {{item->handle(), "label", 0}}};
        EXPECT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
        await([&] { return authoring.captured.has_value(); });
    };
    capture();
    ASSERT_TRUE(authoring.captured);
    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent input;
    input.assignments = authoring.captured->assignments;
    input.assignments.localized[0].desired = "Client pump edit";
    ASSERT_TRUE(submit_browser_intent(authoring, input, now(), error)) << error;
    await([&] { return authoring.outcome && !authoring.acknowledgment; });
    ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Client pump edit");
    EXPECT_EQ(authoring.next_sequence, 2);
    capture();
    ASSERT_TRUE(authoring.captured);
    input.assignments = authoring.captured->assignments;
    input.assignments.localized[0].desired = "Committed before disconnect";
    ASSERT_TRUE(submit_browser_intent(authoring, input, now(), error)) << error;
    const auto digest = authoring.pending_key.digest;
    // Send the edit and let the server accept it, but do not deliver its reply
    // to the client state. Closing the socket must preserve the ambiguous intent.
    ASSERT_TRUE(pump_browser_connection(client.connection, client.session));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (store.commit_sequence() < 2 && std::chrono::steady_clock::now() < deadline) {
        pump();
    }
    ASSERT_EQ(store.commit_sequence(), 2);
    close_browser_connection(client.connection);
    close_browser_session(client.session);
    ASSERT_TRUE(authoring.pending);
    EXPECT_EQ(authoring.pending_key.digest, digest);
    connect_client();
    ASSERT_TRUE(begin_browser_authoring(authoring, 41, 5, now(), error)) << error;
    await([&] { return !authoring.pending && authoring.phase == BrowserAuthoringPhase::ready && !authoring.acknowledgment; });
    ASSERT_TRUE(authoring.outcome);
    EXPECT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(authoring.outcome->request.digest, digest);
    EXPECT_EQ(authoring.stream, stream_number);
    EXPECT_EQ(authoring.next_sequence, 3);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Committed before disconnect");
}

void WorkspaceAuthoringPeer::check_membership_updates(bool duplicate)
{
    using namespace nw::toolset;
    struct Client {
        BrowserConnection connection;
        BrowserSession session;
        uint64_t request = 0, subscription = 0;
#ifdef ROLLNW_TEST_CLIENT_SCENES
        render::viewer::PreviewRenderResources resources{nullptr};
        render::viewer::ViewerSession viewer{resources};
        BrowserAreaPresentation presentation;
        const render::viewer::PreviewScene* initial_scene = nullptr;
        uint64_t scene_generation = 0;
        bool owns_cache_mount = false;
#endif
        ~Client()
        {
#ifdef ROLLNW_TEST_CLIENT_SCENES
            viewer.clear(); // Release resource consumers before deleting session files.
            if (owns_cache_mount) { kernel::resman().unload_module(); }
#endif
            close_browser_connection(connection);
            close_browser_session(session);
        }
    } readers[2];
    const auto metadata = project / "shared/module.ifo.json";
    catalog.resources.push_back({2, uint32_t(fs::file_size(metadata)), ResourceType::ifo, "module.ifo.json", "Module", "json", true});
    catalog.sources.push_back({metadata, fs::last_write_time(metadata)});
#ifdef ROLLNW_TEST_CLIENT_SCENES
    const auto model_path = project / "member-display.mdl";
    write(model_path, "newmodel member_display\nsetsupermodel member_display NULL\nbeginmodelgeom member_display\nnode dummy root\nparent NULL\nendnode\nendmodelgeom member_display\ndonemodel member_display\n");
    catalog.resources.push_back({3, uint32_t(fs::file_size(model_path)), ResourceType::mdl, "member_display.mdl", "Member", "binary", false});
    catalog.sources.push_back({model_path, fs::last_write_time(model_path)});
    ASSERT_TRUE(kernel::objects().components().add_visual_model(item->handle(),
        {.model = Resref{"member_display"}, .kind = ObjectVisualModelKind::item_model}));
#endif

    AccessToken credential{};
    credential.fill(0x11);
    const auto now = [] { return nw::server::detail::network_time_ms(); };
    const auto await = [&](const auto& done) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (!done() && std::chrono::steady_clock::now() < deadline) {
            pump();
            for (auto& reader : readers) {
                if (reader.session.phase != BrowserPhase::disconnected) {
                    EXPECT_TRUE(pump_browser_connection(reader.connection, reader.session)) << reader.session.diagnostic;
                }
            }
        }
        EXPECT_TRUE(done());
    };
    for (size_t i = 0; i < 2; ++i) {
        auto& reader = readers[i];
        ASSERT_TRUE(start_browser_session(reader.session, project / ("membership-cache-" + std::to_string(i)), error)) << error;
        ASSERT_TRUE(connect_browser(reader.connection, reader.session, transport.port, credential, error)) << error;
    }
    await([&] { return std::ranges::all_of(readers, [](const auto& r) { return r.session.phase == BrowserPhase::finalize; }); });
    ASSERT_FALSE(HasFailure());
    for (auto& reader : readers) {
        // The synthetic profile/registry are already initialized by the fixture.
        // Do not replace those server services while finalizing these local clients.
        reader.session.phase = BrowserPhase::ready;
        ASSERT_TRUE(enable_browser_views(reader.session, reader.connection.views, now(), error)) << error;
    }
    await([&] { return std::ranges::all_of(readers, [](const auto& r) { return r.connection.views.discovered; }); });
    ASSERT_FALSE(HasFailure());
    transport.toolset_text_authoring = true;
    auto& authoring = readers[0].connection.authoring;
    ASSERT_TRUE(begin_browser_authoring(authoring, 41, 5, now(), error)) << error;
    await([&] { return authoring.phase == BrowserAuthoringPhase::ready; });
    ASSERT_FALSE(HasFailure());
    const auto original = item->handle();
    auto handle = original;
    const WorkspaceAreaMemberGrant target{root, handle};
    WorkspaceCaptureQuery query;
    query.removals = {target};
    ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
    await([&] { return authoring.captured.has_value(); });
    ASSERT_FALSE(HasFailure());
    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(authoring.captured->removals.empty());
    EXPECT_EQ(store.commit_sequence(), 0u);
    for (auto& reader : readers) {
        ASSERT_TRUE(open_browser_area(reader.session, reader.connection.views, 1, true, now(), reader.request, error, true, true, true)) << error;
    }
    await([&] { return std::ranges::all_of(readers, [](const auto& r) { return r.connection.views.rows[0].phase == BrowserViewPhase::ready; }); });
    ASSERT_FALSE(HasFailure());
    for (auto& reader : readers) {
        reader.subscription = reader.connection.views.rows[0].accepted.key.context.subscription;
#ifdef ROLLNW_TEST_CLIENT_SCENES
        if (&reader == &readers[0]) {
            kernel::resman().unfreeze();
            ASSERT_TRUE(kernel::resman().load_module(reader.session.resources_path));
            reader.owns_cache_mount = true;
            kernel::resman().build_registry();
            ASSERT_TRUE(publish_browser_resources(reader.session, kernel::resman(), error)) << error;
            const auto& snapshot = std::get<AreaViewSnapshot>(reader.connection.views.rows[0].snapshot);
            NwnAreaAssets assets;
            ASSERT_TRUE(begin_nwn_area_assets(reader.session, kernel::resman(), {&snapshot, 1}, ObjectVisualRenderMode::toolset, assets, error)) << error;
            await([&] {
                const auto phase = advance_nwn_area_assets(reader.session, kernel::resman(), assets);
                EXPECT_NE(phase, NwnTileAssetPhase::failed) << assets.tiles.diagnostic;
                return phase == NwnTileAssetPhase::ready || phase == NwnTileAssetPhase::failed;
            });
            ASSERT_FALSE(HasFailure());
            ASSERT_TRUE(publish_nwn_area_assets(reader.session, kernel::resman(), assets, error)) << error;
            ASSERT_TRUE(install_browser_area_presentation(reader.session, reader.connection.views, reader.request,
                assets, reader.viewer, reader.presentation, now(), error))
                << error;
            ASSERT_EQ(reader.viewer.scene()->static_models.size(), 1u);
            EXPECT_TRUE(reader.session.complete[2]);
            reader.initial_scene = reader.viewer.scene();
            reader.scene_generation = reader.viewer.scene_generation();
            reader.viewer.set_area_object_selection_enabled(true);
            ASSERT_TRUE(reader.viewer.set_area_object_selection(item->handle()));
        } else
#endif
        {
            ASSERT_TRUE(install_browser_views(reader.connection.views, {&reader.request, 1}, now(), error)) << error;
        }
    }
    await([&] { return std::ranges::all_of(readers, [](const auto& r) { return r.connection.views.rows[0].phase == BrowserViewPhase::live; }); });
    ASSERT_FALSE(HasFailure());
    authoring.member_edit = BrowserMemberEdit{1, 0, {target}, duplicate};
    ASSERT_TRUE(advance_browser_member_edits(authoring, true, now(), error)) << error;
    await([&] { return authoring.captured.has_value(); });
    ASSERT_FALSE(HasFailure());
    ASSERT_EQ(authoring.captured->status, WorkspaceCaptureStatus::ready);
#ifdef ROLLNW_TEST_CLIENT_SCENES
    std::optional<BrowserCreationSelection> creation;
#endif
    for (size_t change = 0; change < 4; ++change) {
        const bool removed = duplicate ? change % 2 != 0 : change % 2 == 0;
        const size_t count = (duplicate ? 1u : 0u) + (removed ? 0u : 1u);
        if (change) {
            ASSERT_EQ(authoring.history.size(), 1u);
            ASSERT_TRUE(submit_browser_history(authoring, change == 2, now(), error)) << error;
        } else {
            ASSERT_TRUE(advance_browser_member_edits(authoring, true, now(), error)) << error;
#ifdef ROLLNW_TEST_CLIENT_SCENES
            if (duplicate) {
                auto selected = capture_browser_area_selection(readers[0].session, readers[0].connection.views,
                    readers[0].viewer, readers[0].presentation, catalog.resources.front().path, original);
                ASSERT_TRUE(selected);
                creation = BrowserCreationSelection{*selected, authoring.pending_key};
            }
#endif
        }
        await([&] { return authoring.outcome && !authoring.acknowledgment
                        && std::ranges::all_of(readers, [](const auto& r) { return r.connection.views.area_updates[0].phase == BrowserViewPhase::ready; }); });
        ASSERT_FALSE(HasFailure());
        ASSERT_EQ(authoring.outcome->outcome.status, WorkspaceOutcomeStatus::committed) << authoring.outcome->outcome.diagnostic;
        if (duplicate && change == 0) {
            ASSERT_TRUE(authoring.outcome->created);
            ASSERT_EQ(authoring.outcome->created->objects.size(), 1u);
            handle = authoring.outcome->created->objects.front();
            EXPECT_NE(handle, original);
        }
        for (auto& reader : readers) {
            auto& browser = reader.connection.views;
            ASSERT_TRUE(std::holds_alternative<AreaMembershipDelta>(browser.area_updates[0].snapshot));
            const auto& delta = std::get<AreaMembershipDelta>(browser.area_updates[0].snapshot);
            EXPECT_EQ(delta.context.subscription, reader.subscription);
            EXPECT_EQ(delta.baseline, browser.rows[0].accepted.key.context.sequence);
            EXPECT_EQ(delta.removed.size(), removed ? 1u : 0u);
            EXPECT_EQ(delta.inserted.objects.size(), removed ? 0u : 1u);
#ifdef ROLLNW_TEST_CLIENT_SCENES
            if (&reader == &readers[0]) {
                BrowserMembershipAssets prepared;
                const auto camera = reader.viewer.camera().get_position();
                const auto camera_target = reader.viewer.camera().get_target();
                await([&] {
                    const bool ready = advance_browser_membership_assets(reader.session, browser, reader.viewer,
                        reader.presentation, now(), prepared, error);
                    EXPECT_TRUE(error.empty()) << error;
                    return ready || !error.empty();
                });
                ASSERT_FALSE(HasFailure());
                ASSERT_TRUE(install_browser_area_membership_presentation(reader.session, browser, prepared.key,
                    prepared.resource_generation, prepared.publication, prepared.scenes, reader.viewer, reader.presentation, now(), error))
                    << error;
                EXPECT_EQ(reader.viewer.scene(), reader.initial_scene);
                EXPECT_EQ(reader.viewer.scene_generation(), reader.scene_generation);
                EXPECT_EQ(reader.viewer.camera().get_position(), camera);
                EXPECT_EQ(reader.viewer.camera().get_target(), camera_target);
                EXPECT_EQ(reader.viewer.active_object(), duplicate && change == 0 ? original : ObjectHandle{});
                ASSERT_EQ(reader.viewer.scene()->area_objects.size(), count);
                EXPECT_EQ(reader.viewer.scene()->static_models.size(), duplicate ? 1u : (removed ? 0u : 1u));
                if (!removed) {
                    EXPECT_NE(std::ranges::find(reader.viewer.scene()->area_objects, handle), reader.viewer.scene()->area_objects.end());
                    if (!duplicate || change != 0) { ASSERT_TRUE(reader.viewer.set_area_object_selection(handle)); }
                }
            } else
#endif
            {
                ASSERT_TRUE(install_browser_area_updates(browser, {&reader.request, 1}, now(), error)) << error;
            }
            const auto& installed = std::get<AreaViewSnapshot>(browser.rows[0].snapshot);
            ASSERT_EQ(installed.view.objects.size(), count);
            if (!removed) { EXPECT_NE(std::ranges::find(installed.view.objects, handle, &ViewObject::object), installed.view.objects.end()); }
            if (duplicate) { EXPECT_NE(std::ranges::find(installed.view.objects, original, &ViewObject::object), installed.view.objects.end()); }
            EXPECT_EQ(browser.rows[0].request, reader.request);
        }
        await([&] { return std::ranges::all_of(readers, [](const auto& r) { return r.connection.views.area_updates[0].phase == BrowserViewPhase::live; }); });
        ASSERT_FALSE(HasFailure());
#ifdef ROLLNW_TEST_CLIENT_SCENES
        if (duplicate && change == 0) {
            auto& first = readers[0];
            auto selected = take_browser_creation_selection(first.session, first.connection.views, first.viewer,
                first.presentation, catalog.resources.front().path, authoring, creation);
            ASSERT_TRUE(selected);
            ASSERT_TRUE(apply_browser_area_selection(*selected, first.session, first.connection.views, first.viewer,
                first.presentation, catalog.resources.front().path, now(), error))
                << error;
            EXPECT_EQ(first.viewer.active_object(), handle);
            EXPECT_EQ(first.viewer.scene(), first.initial_scene);
            EXPECT_EQ(first.viewer.scene_generation(), first.scene_generation);
        }
#endif
    }
    for (const auto& reader : readers) {
        EXPECT_FALSE(reader.session.complete[0]);
    } // No authored CAF transfer.
#ifdef ROLLNW_TEST_CLIENT_SCENES
    EXPECT_FALSE(readers[1].session.complete[2]); // The snapshot-only peer did not acquire the model.
#endif
    EXPECT_EQ(store.commit_sequence(), 4u);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.front()->handle(), original);
    auto& first = readers[0];
    ASSERT_TRUE(close_browser_views(first.connection.views, {&first.request, 1}, now(), error)) << error;
    await([&] { return transport.connections[peer(authoring.stream)].subscriptions.rows.empty(); });
    ASSERT_FALSE(HasFailure());
    ASSERT_TRUE(request_browser_capture(authoring, query, now(), error)) << error;
    await([&] { return authoring.captured.has_value(); });
    ASSERT_FALSE(HasFailure());
    EXPECT_EQ(authoring.captured->status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(authoring.captured->removals.empty());
    EXPECT_EQ(store.commit_sequence(), 4u);
}

TEST_F(WorkspaceAuthoringPeer, ProductionMembershipUndoKeepsTwoClientSubscriptionsLive)
{
    check_membership_updates(false);
}

TEST_F(WorkspaceAuthoringPeer, ProductionDuplicateSelectsInsertedCopyAndKeepsTwoClientSubscriptionsLive)
{
    check_membership_updates(true);
}

TEST_F(WorkspaceAuthoringPeer, NamedCaptureFeedsWireEditAndReportsNewSlotVersion)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    ASSERT_NO_FATAL_FAILURE(permit(first.stream, selections));
    WorkspaceCaptureQuery query{1, 41, 5, {}, {{item->handle(), "label", 0}}};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply received;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&received, 1}, error)) << bytes << error;
        EXPECT_EQ(received.request, query.request);
        return received;
    };
    auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.localized.size(), 1u);
    EXPECT_EQ(initial.assignments.localized[0].expected, "Initial");
    EXPECT_EQ(initial.assignments.localized[0].desired, "Initial");
    EXPECT_EQ(initial.assignments.localized[0].target, selections.front());
    const auto version = initial.assignments.localized[0].version;
    EXPECT_EQ(version, 1u);
    EXPECT_EQ(store.commit_sequence(), 0);
    auto denied = capture(1);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.assignments.localized.empty());
    query.texts[0].field = "object_name"; // This profile declares label, not NWN names.
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    query.texts[0].field = "label";
    query.texts[0].translation = UINT32_MAX;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    const std::array fields{selections.front(), TextFieldSelection{item->handle(), 1, UINT32_MAX}};
    ASSERT_NO_FATAL_FAILURE(permit(first.stream, fields));
    query.texts.push_back({item->handle(), "label", 0});
    auto both = capture(0);
    ASSERT_EQ(both.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(both.assignments.strrefs.size(), 1u);
    ASSERT_EQ(both.assignments.localized.size(), 1u);
    EXPECT_EQ(both.assignments.strrefs[0].expected, both.assignments.strrefs[0].desired);
    WorkspaceIntent input;
    input.store_token = first.context.store_token;
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = both.assignments;
    input.assignments.localized[0].desired = "Captured then changed";
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    ++query.request;
    auto changed = capture(0);
    ASSERT_EQ(changed.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(changed.assignments.localized.size(), 1u);
    EXPECT_EQ(changed.assignments.localized[0].expected, "Captured then changed");
    EXPECT_EQ(changed.assignments.localized[0].version, version + 1);
    EXPECT_EQ(store.commit_sequence(), 1);
    ++query.generation;
    auto stale = capture(0);
    EXPECT_EQ(stale.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(stale.assignments.localized.empty());
    EXPECT_TRUE(stale.assignments.strrefs.empty());
    EXPECT_EQ(store.commit_sequence(), 1);
    (void)second;
}

TEST_F(WorkspaceAuthoringPeer, LocalPolicyGrantsDeclaredTextOnlyInsideLiveAreaScope)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    auto& peer_state = transport.connections[peer(first.stream)];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    peer_state.subscriptions.grant.capabilities = read_area_views;
    peer_state.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    peer_state.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    WorkspaceCaptureQuery query{1, 41, 5, {}, {{item->handle(), "label", 0}, {item->handle(), "tag", plain_text_selector}}};
    query.variables = {{item->handle(), "scope_value", ScalarVariableType::integer}};
    const auto capture = [&](size_t client) {
        std::string bytes;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error));
        send_wire(client, bytes);
        bytes = receive_wire(client);
        while (bytes.starts_with("RNVI")) {
            const std::string_view control_wire = bytes;
            ViewInterestMessage control;
            EXPECT_TRUE(decode_view_interests({&control_wire, 1}, {&control, 1}, error));
            EXPECT_EQ(control.op, ViewInterestOp::resync);
            bytes = receive_wire(client);
        }
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.assignments.localized.size(), 1u);
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = baseline.assignments;
    ASSERT_EQ(input.assignments.variables.size(), 1u);
    input.assignments.variables[0].values.desired_present = true;
    input.assignments.variables[0].values.desired.integer = 31;
    input.assignments.localized[0].desired = "Local policy edit";
    ASSERT_EQ(input.assignments.strings.size(), 1u);
    input.assignments.strings[0].desired = "local_policy_tag";
    // External source drift is proven unconsumed, not an ambiguous disconnect.
    const auto before = source();
    const auto path = project / "shared/areas/one.caf.json";
    const auto modified = fs::last_write_time(path);
    write(path, before + " ");
    auto refused = outcome(0, input);
    EXPECT_EQ(refused.outcome.status, WorkspaceOutcomeStatus::not_committed);
    EXPECT_FALSE(refused.outcome.diagnostic.empty());
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_FALSE(transport.connections[peer(first.stream)].closed);
    write(path, before);
    fs::last_write_time(path, modified);
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Local policy edit");
    EXPECT_EQ(store.commit_sequence(), 1);
    ASSERT_NE(kernel::objects().components().find_locals(item->handle()), nullptr);
    EXPECT_EQ(kernel::objects().components().find_locals(item->handle())->get_int("scope_value"), 31);
    EXPECT_EQ(kernel::objects().get_by_tag("local_policy_tag"), item);
    // The committed cut invalidates the old scope. New captures need a reopened
    // live Area; an old field grant alone cannot authorize another edit.
    ++query.request;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    (void)second;
}

TEST_F(WorkspaceAuthoringPeer, WireEditRetryUndoAndRevocationUseAuthenticatedStream)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    ASSERT_GT(first.stream, 0);
    ASSERT_NE(first.stream, second.stream);
    ASSERT_NO_FATAL_FAILURE(permit(first.stream, selections));
    auto input = edit("From peer");
    input.stream = first.stream;
    const auto accepted = outcome(0, input);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "From peer");
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(store.files_sequence(), 0);
    EXPECT_NE(source().find("Initial"), std::string::npos);
    const auto repeated = outcome(0, input);
    EXPECT_EQ(repeated.outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(store.commit_sequence(), 1);
    // A different authenticated peer cannot replay or query another stream.
    EXPECT_EQ(nlohmann::json::parse(transmit(1, input))["status"], "forbidden");
    std::string query;
    ASSERT_TRUE(encode_workspace_queries({&accepted.request, 1}, {&query, 1}));
    send_wire(1, query);
    EXPECT_EQ(nlohmann::json::parse(receive_wire(1))["status"], "forbidden");
    // The originating peer can reconcile through the existing outcome query.
    send_wire(0, query);
    const auto bytes = receive_wire(0);
    const std::string_view wire = bytes;
    WorkspaceOutcomeReply reconciled;
    ASSERT_TRUE(decode_workspace_outcomes({&wire, 1}, {&reconciled, 1}));
    EXPECT_EQ(reconciled.outcome.commit, accepted.outcome.commit);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_EQ(store.commit_sequence(), 2);
    ASSERT_NO_FATAL_FAILURE(permit(first.stream, {}));
    // Revocation does not hide already committed outcomes.
    EXPECT_EQ(outcome(0, input).outcome.commit, accepted.outcome.commit);
    input = edit("Denied");
    input.stream = first.stream;
    input.sequence = 3;
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::rejected);
}

TEST_F(WorkspaceAuthoringPeer, DependenciesAndValidFramesAreRequiredBeforeAcceptance)
{
    SteamNetworkingIPAddr address;
    address.SetIPv4(0x7f000001, transport.port);
    clients[0] = transport.sockets->ConnectByIPAddress(address, 0, nullptr);
    ASSERT_NE(clients[0], k_HSteamNetConnection_Invalid);
    send_wire(0, nlohmann::json{{"version", protocol_version}, {"kind", "hello"}, {"token", std::string(64, '1')}}.dump());
    EXPECT_EQ(nlohmann::json::parse(receive_wire(0))["kind"], "module_dependencies");
    auto input = edit("After readiness");
    EXPECT_EQ(nlohmann::json::parse(transmit(0, input))["status"], "unavailable");
    EXPECT_EQ(store.commit_sequence(), 0);
    send_wire(0, nlohmann::json{{"version", protocol_version}, {"kind", "dependencies_ready"}, {"world", "41"}}.dump());
    EXPECT_EQ(receive(0).kind, BrowserMessageKind::ready);
    const auto opened = open_stream(0);
    ASSERT_NO_FATAL_FAILURE(permit(opened.stream, selections));
    input.stream = opened.stream;
    auto foreign = input;
    foreign.store_token = std::string(64, 'f');
    EXPECT_EQ(nlohmann::json::parse(transmit(0, foreign))["status"], "forbidden");
    std::string encoded;
    ASSERT_TRUE(encode_workspace_intents({&input, 1}, {&encoded, 1}, error)) << error;
    encoded.pop_back();
    send_wire(0, encoded);
    EXPECT_EQ(nlohmann::json::parse(receive_wire(0))["status"], "invalid_input");
    WorkspaceRequest key;
    WorkspaceOutcome prior;
    ASSERT_TRUE(identify_workspace_intents({&input, 1}, {&key, 1}, error)) << error;
    ASSERT_TRUE(store.query_outcomes({&key, 1}, {&prior, 1}, error)) << error;
    EXPECT_EQ(prior.status, WorkspaceOutcomeStatus::not_committed);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "After readiness");
}

TEST_F(WorkspaceAuthoringPeer, NoImplicitGrantsAndFailedGrantBatchPreservesExistingFields)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    auto input = edit("Not granted");
    input.stream = second.stream;
    EXPECT_EQ(outcome(1, input).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    ASSERT_NO_FATAL_FAILURE(permit(first.stream, selections));
    const std::array indices{peer(first.stream), peer(second.stream)};
    const std::array grants{WorkspaceAuthoringGrant{first.stream, 41, 5, {}, {}},
        WorkspaceAuthoringGrant{first.stream, 41, 5, {}, selections}}; // Wrong peer's stream.
    EXPECT_FALSE(grant_transport_authoring(transport, indices, grants, error));
    input.stream = first.stream;
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Not granted");
}

TEST_F(WorkspaceAuthoringConnected, TwoPeersAckCheckpointWhileCompactEditsContinue)
{
    EXPECT_EQ(connect(0).content_revision, 1u);
    EXPECT_EQ(connect(1).content_revision, 1u);
    auto admitted = grant();
    auto request = edit("First");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    ASSERT_TRUE(browser_publication_pending(transport));
    for (size_t i = 0; i < 2; ++i) {
        const auto patch = receive(i);
        ASSERT_EQ(patch.kind, BrowserMessageKind::resource_patch);
        EXPECT_EQ(patch.content_revision, 2u);
        ASSERT_EQ(patch.patches.size(), 1u);
        EXPECT_EQ(patch.patches[0].id, 1u);
    }
    request = edit("Second");
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_FALSE(checkpoint_workspace_authoring(owner, error));
    EXPECT_FALSE(owner.fenced());
    WorkspaceCheckpointStatus status;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::deferred);
    EXPECT_TRUE(error.empty());
    ack(0, 2);
    pump();
    EXPECT_TRUE(browser_publication_pending(transport));
    ack(1, 2);
    await_barrier();
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::checkpointed);
    EXPECT_EQ(store.files_sequence(), 2);
    for (size_t i = 0; i < 2; ++i) {
        const auto patch = receive(i);
        ASSERT_EQ(patch.kind, BrowserMessageKind::resource_patch);
        EXPECT_EQ(patch.content_revision, 3u);
        ack(i, 3);
    }
    await_barrier();
    EXPECT_NE(source().find("Second"), std::string::npos);
}
class WorkspaceAuthoringConnectedBootstrap : public WorkspaceAuthoringConnected {
protected:
    bool existing_uuid() const override { return false; }
};

TEST_F(WorkspaceAuthoringConnectedBootstrap, UuidPublicationPrecedesEditCheckpointAndShutdownDrains)
{
    EXPECT_EQ(connect(0).content_revision, 1u);
    EXPECT_EQ(connect(1).content_revision, 1u);
    ASSERT_TRUE(item->uuid.is_nil());
    auto admitted = grant();
    auto request = edit("First");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_FALSE(item->uuid.is_nil());
    EXPECT_EQ(store.commit_sequence(), 2);
    EXPECT_EQ(store.files_sequence(), 1);
    EXPECT_EQ(source().find("First"), std::string::npos);
    for (size_t i = 0; i < 2; ++i) {
        const auto patch = receive(i);
        ASSERT_EQ(patch.kind, BrowserMessageKind::resource_patch);
        EXPECT_EQ(patch.content_revision, 2u);
    }
    EXPECT_FALSE(checkpoint_workspace_authoring(owner, error));
    EXPECT_FALSE(owner.fenced());
    ack(0, 2);
    ack(1, 2);
    await_barrier();
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(store.files_sequence(), 2);
    EXPECT_NE(source().find("First"), std::string::npos);
    for (size_t i = 0; i < 2; ++i) {
        ASSERT_EQ(receive(i).content_revision, 3u);
    }
    request = edit("At shutdown");
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(browser_publication_pending(transport));
    close_transport(transport);
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(store.files_sequence(), store.commit_sequence());
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_NE(source().find("At shutdown"), std::string::npos);
    EXPECT_FALSE(owner.ready());
}
} // namespace

TEST_F(WorkspaceAuthoringPeer, PlainStringWireEditsUndoAndRedoWithDurableOutcomes)
{
    connect(0);
    const auto opened = open_stream(0);
    const TextFieldSelection tag{item->handle(), 2, plain_text_selector};
    ASSERT_NO_FATAL_FAILURE(permit(opened.stream, {&tag, 1}));
    WorkspaceCaptureQuery query{1, 41, 5, {}, {{item->handle(), "tag", plain_text_selector}}};
    std::string bytes;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
    send_wire(0, bytes);
    bytes = receive_wire(0);
    const std::string_view wire = bytes;
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&captured, 1}, error)) << error;
    ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(captured.assignments.strings.size(), 1u);
    const auto initial = captured.assignments.strings[0].expected;
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = opened.stream;
    input.sequence = 1;
    input.assignments = captured.assignments;
    input.assignments.strings[0].desired = "wire_tag";
    const auto accepted = outcome(0, input);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().get_by_tag("wire_tag"), item);
    EXPECT_EQ(outcome(0, input).outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(store.commit_sequence(), 1);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = opened.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{opened.stream, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(item->tag.view(), initial);
    EXPECT_EQ(kernel::objects().get_by_tag("wire_tag"), nullptr);
    // Production local-owner policy must derive the string grant from history
    // after the resource is reopened at the current publication.
    transport.toolset_text_authoring = true;
    auto& connection = transport.connections[peer(opened.stream)];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots,
                                   [&](const auto& row) { return row.source.object == root; })
        - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.authoring_fields.texts.clear();
    connection.subscriptions.grant.capabilities = read_area_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    undo.sequence = 3;
    undo.compensation.transition = 2;
    undo.compensation.phase = ObjectHistoryPhase::undone;
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().get_by_tag("wire_tag"), item);
    EXPECT_EQ(store.commit_sequence(), 3);
}

TEST_F(WorkspaceAuthoringTest, SpatialWireIntentCommitsAndCompensatesWithCurrentGrants)
{
    const auto root_row = std::ranges::find(views.authority.roots, root, [](const auto& row) { return row.source.object; });
    ASSERT_NE(root_row, views.authority.roots.end());
    const auto baseline = root_row->changed_sequence;
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    auto admitted = grant();
    admitted.spatial = selected;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
    ASSERT_EQ(request.assignments.spatial.size(), 1u);
    const auto initial = request.assignments.spatial[0].expected;
    request.assignments.spatial[0].desired = {12.0f, 34.0f, 5.0f};
    std::string wire;
    ASSERT_TRUE(encode_workspace_intents({&request, 1}, {&wire, 1}, error)) << error;
    const std::string_view bytes = wire;
    WorkspaceIntent decoded;
    ASSERT_TRUE(decode_workspace_intents({&bytes, 1}, {&decoded, 1}, error)) << error;
    const auto before = source();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&decoded, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, request.assignments.spatial[0].desired);
    EXPECT_EQ(source(), before);
    const auto cut = store.commit_sequence();
    ASSERT_EQ(root_row->area_changes.size(), 1u);
    const auto& retained = root_row->area_changes.back();
    EXPECT_EQ(retained.baseline, baseline);
    EXPECT_EQ(retained.sequence, cut);
    ASSERT_EQ(retained.count, 1u);
    EXPECT_EQ(retained.objects[0].object, item->handle());
    EXPECT_EQ(retained.objects[0].position, request.assignments.spatial[0].desired);
    EXPECT_EQ(retained.objects[0].orientation, kernel::objects().components().find_spatial(item->handle())->orientation);
    EXPECT_EQ(retained.objects[0].scale, kernel::objects().components().find_spatial(item->handle())->scale);
    EXPECT_GT(cut, store.files_sequence());
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&decoded, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    EXPECT_EQ(root_row->area_changes.size(), 1u);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    admitted.spatial = {};
    ObjectAssignmentBatch unavailable;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, unavailable, error, selected));
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(root_row->area_changes.size(), 1u);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, request.assignments.spatial[0].desired);
    admitted.spatial = selected;
    undo.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, initial);
    ASSERT_EQ(root_row->area_changes.size(), 2u);
    EXPECT_EQ(root_row->area_changes.back().baseline, cut);
    EXPECT_EQ(root_row->area_changes.back().objects[0].position, initial);
    entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    undo.sequence = 4;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(root_row->area_changes.size(), 3u);
    EXPECT_EQ(root_row->area_changes.back().objects[0].position, request.assignments.spatial[0].desired);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(store.files_sequence(), store.commit_sequence());
    const auto saved = nlohmann::json::parse(source());
    EXPECT_EQ(saved["items"][0]["components"]["location"]["position"], nlohmann::json::array({12.0f, 34.0f, 5.0f}));
}

TEST_F(WorkspaceAuthoringTest, PolygonTranslationsRetainSpatialCutsButRotationAndScaleResync)
{
    const std::array points{glm::vec3{0, 0, 0}, glm::vec3{2, 0, 0}, glm::vec3{0, 2, 0}};
    ASSERT_TRUE(kernel::objects().components().set_geometry(item->handle(), points));
    const auto root_row = std::ranges::find(views.authority.roots, root, [](const auto& row) { return row.source.object; });
    ASSERT_NE(root_row, views.authority.roots.end());
    const std::array fields{ObjectSpatialField::position, ObjectSpatialField::orientation, ObjectSpatialField::scale, ObjectSpatialField::position};
    for (size_t i = 0; i < fields.size(); ++i) {
        const std::array selected{ObjectSpatialTarget{item->handle(), fields[i]}};
        auto admitted = grant();
        admitted.spatial = selected;
        WorkspaceIntent request;
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = static_cast<int64_t>(i + 1);
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
        request.assignments.spatial[0].desired = request.assignments.spatial[0].expected + glm::vec3{1};
        const auto baseline = root_row->changed_sequence;
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
        if (fields[i] == ObjectSpatialField::position) {
            ASSERT_EQ(root_row->area_changes.size(), 1u);
            const auto& cut = root_row->area_changes.back();
            EXPECT_EQ(cut.baseline, baseline);
            ASSERT_EQ(cut.count, 1u);
            EXPECT_EQ(cut.objects[0].position, request.assignments.spatial[0].desired);
        } else {
            EXPECT_TRUE(root_row->area_changes.empty());
        }
        const auto* geometry = kernel::objects().components().find_geometry(item->handle());
        ASSERT_NE(geometry, nullptr);
        EXPECT_TRUE(std::ranges::equal(geometry->points, points));
    }
}

TEST_F(WorkspaceAuthoringTest, SpatialSqlFailureDoesNotPublishMoveOrHistory)
{
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    auto admitted = grant();
    admitted.spatial = selected;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
    const auto initial = request.assignments.spatial[0].expected;
    request.assignments.spatial[0].desired = {12.0f, 34.0f, 5.0f};
    const auto before = source();
    sql("CREATE TRIGGER fail_accept BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, initial);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    for (const auto& row : views.authority.roots) {
        EXPECT_TRUE(row.area_changes.empty());
    }
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringTest, SpatialRetentionEvictsOldCutsAndClearsOnOtherChanges)
{
    const auto root_row = std::ranges::find(views.authority.roots, root, [](const auto& row) { return row.source.object; });
    ASSERT_NE(root_row, views.authority.roots.end());
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position},
        ObjectSpatialTarget{item->handle(), ObjectSpatialField::scale}};
    auto admitted = grant();
    admitted.spatial = selected;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    std::vector<uint64_t> cuts{root_row->changed_sequence};
    for (int i = 1; i <= 10; ++i) {
        request.sequence = i;
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
        request.assignments.spatial[0].desired = {float(i), 2.0f, 3.0f};
        request.assignments.spatial[1].desired = glm::vec3{float(i + 1)};
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
        cuts.push_back(store.commit_sequence());
        ASSERT_EQ(root_row->area_changes.size(), std::min(size_t(i), view_area_cuts_limit));
        const auto& last = root_row->area_changes.back();
        ASSERT_EQ(last.count, 1u); // Two fields become one complete object row.
        EXPECT_EQ(last.objects[0].position, request.assignments.spatial[0].desired);
        EXPECT_EQ(last.objects[0].scale, request.assignments.spatial[1].desired);
    }
    for (size_t i = 0; i < root_row->area_changes.size(); ++i) {
        EXPECT_EQ(root_row->area_changes[i].baseline, cuts[i + 2]);
        EXPECT_EQ(root_row->area_changes[i].sequence, cuts[i + 3]);
    }
    auto text = edit("New label");
    text.sequence = 11;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&text, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(root_row->area_changes.empty());
    const auto baseline = root_row->changed_sequence;
    request.sequence = 12;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
    request.assignments.spatial[0].desired.x += 1;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(root_row->area_changes.size(), 1u);
    EXPECT_EQ(root_row->area_changes.back().baseline, baseline);
}

TEST_F(WorkspaceAuthoringPeer, ExplicitSpatialGrantsSeparateClientsAndRecheckCompensation)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    const auto first_peer = peer(first.stream);
    WorkspaceAuthoringGrant granted{first.stream, 41, 5, {}, {}, selected};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.spatial.assign(selected.begin(), selected.end());
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    query.spawns = {item->handle()};
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    query.spawns.clear();
    auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.spatial.size(), 1u);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    query.spatial[0].field = ObjectSpatialField::orientation;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    query.spatial[0].field = ObjectSpatialField::position;
    WorkspaceIntent move;
    move.store_token = first.context.store_token;
    move.stream = first.stream;
    move.sequence = 1;
    move.assignments = initial.assignments;
    move.assignments.spatial[0].desired = {5.0f, 6.0f, 7.0f};
    auto forged = move;
    forged.stream = second.stream;
    const auto second_peer = peer(second.stream);
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, initial.assignments.spatial[0].expected);
    const auto accepted = outcome(0, move);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(outcome(0, move).outcome.commit, accepted.outcome.commit);
    const auto current = capture(0);
    ASSERT_EQ(current.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(current.assignments.spatial.size(), 1u);
    EXPECT_EQ(current.assignments.spatial[0].version, 2u);
    EXPECT_EQ(current.assignments.spatial[0].expected, move.assignments.spatial[0].desired);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = first.context.store_token;
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    granted.spatial = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    granted.spatial = selected;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, initial.assignments.spatial[0].expected);
    entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    undo.sequence = 4;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, move.assignments.spatial[0].desired);
}

TEST_F(WorkspaceAuthoringPeer, ToolsetSpatialScopeRequiresCurrentPlacedAreaMembership)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    auto& connection = transport.connections[peer(first.stream)];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.spatial = {{item->handle(), ObjectSpatialField::position}};
    const auto capture = [&](size_t client) {
        std::string bytes;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
        send_wire(client, bytes);
        bytes = receive_wire(client);
        while (bytes.starts_with("RNVI")) {
            bytes = receive_wire(client);
        }
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    query.spatial[0].owner = root;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    query.spatial[0].owner = item->handle();
    ASSERT_TRUE(kernel::objects().components().set_area(item->handle(), object_invalid));
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    ASSERT_TRUE(kernel::objects().components().set_area(item->handle(), root.id));
    query.spatial = {{item->handle(), ObjectSpatialField::orientation}, {item->handle(), ObjectSpatialField::position}};
    const auto unordered = capture(0);
    ASSERT_EQ(unordered.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(unordered.assignments.spatial.size(), 2u);
    EXPECT_EQ(unordered.assignments.spatial[0].target.field, ObjectSpatialField::orientation);
    query.spatial = {{item->handle(), ObjectSpatialField::position}};
    auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.assignments.spatial.size(), 1u);
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = baseline.assignments;
    input.assignments.spatial[0].desired = {10.0f, 20.0f, 0.0f};
    ASSERT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    // Simulate the already-tested view handshake renewing this same area scope.
    ASSERT_TRUE(connection.subscriptions.rows.empty());
    subscription.accepted.key.context.subscription = 2;
    subscription.accepted.key.context.sequence = views.authority.sequence;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::ready);
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, baseline.assignments.spatial[0].expected);
    (void)second;
}

class WorkspaceAuthoringSpawns : public WorkspaceAuthoringTest {
protected:
    bool seed_spawn_points() const override { return true; }
};

TEST_F(WorkspaceAuthoringSpawns, PositionOnlyIntentCommitsPointsRetriesAndUndoesAtomically)
{
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    auto admitted = grant();
    admitted.spatial = selected;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
    ASSERT_TRUE(request.assignments.spawns.empty());
    request.assignments.spatial[0].desired = {5, 6, 7};
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    const auto cut = store.commit_sequence();
    const auto* geometry = kernel::objects().components().find_geometry(item->handle());
    ASSERT_NE(geometry, nullptr);
    EXPECT_EQ(geometry->spawn_points[0].position, glm::vec3(6, 8, 10));
    EXPECT_EQ(geometry->spawn_points[0].orientation, 0.5f);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    ASSERT_EQ(entry->effects.spawns.size(), 1u);
    ASSERT_EQ(entry->effects.spatial.size(), 1u);
    for (const auto& row : views.authority.roots) {
        EXPECT_TRUE(row.area_changes.empty());
    }
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    EXPECT_EQ(geometry->spawn_points[0].position, glm::vec3(6, 8, 10));
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    auto saved = nlohmann::json::parse(source());
    EXPECT_EQ(saved["items"][0]["components"]["spawn_points"][0]["position"], nlohmann::json::array({6.0, 8.0, 10.0}));
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    admitted.spatial = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(geometry->spawn_points[0].position, glm::vec3(6, 8, 10));
    admitted.spatial = selected;
    undo.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(geometry->spawn_points[0].position, glm::vec3(1, 2, 3));
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0});
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    saved = nlohmann::json::parse(source());
    EXPECT_EQ(saved["items"][0]["components"]["spawn_points"][0]["position"], nlohmann::json::array({1.0, 2.0, 3.0}));
}

TEST_F(WorkspaceAuthoringSpawns, FailedDurableMovementPreservesPositionAndPoints)
{
    const std::array selected{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    auto admitted = grant();
    admitted.spatial = selected;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, selected)) << error;
    ASSERT_TRUE(request.assignments.spawns.empty());
    request.assignments.spatial[0].desired = {5, 6, 7};
    WorkspaceAuthoringResult result;
    const auto source_before = source();
    const auto sequence_before = store.commit_sequence();
    sql("CREATE TRIGGER fail_spawn_accept BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'spawn fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(store.commit_sequence(), sequence_before);
    EXPECT_EQ(source(), source_before);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0});
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].position, glm::vec3(1, 2, 3));
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringSpawns, ExplicitPointPermissionCannotBeReplacedByPositionPermission)
{
    const std::array points{item->handle()};
    const std::array position{ObjectSpatialTarget{item->handle(), ObjectSpatialField::position}};
    auto admitted = grant();
    admitted.spatial = position;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, points));
    admitted.spawns = points;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, points)) << error;
    ASSERT_EQ(request.assignments.spawns.size(), 1u);
    request.assignments.spawns[0].desired[0].orientation = 1.5f;
    WorkspaceAuthoringResult result;
    admitted.spawns = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].orientation, 0.5f);
    admitted.spawns = points;
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].orientation, 1.5f);
    const auto* entry = owner.history()->find({stream.number, 2});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 3;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 2}, entry->transition, entry->phase};
    admitted.spawns = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    admitted.spawns = points;
    undo.sequence = 4;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].orientation, 0.5f);
    request.sequence = 5;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, position, points)) << error;
    request.assignments.spatial[0].desired = glm::vec3{2};
    request.assignments.spawns[0].desired.clear();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().components().find_spatial(item->handle())->position, glm::vec3{0});
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points.size(), 1u);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
}

class WorkspaceAuthoringSpawnPeer : public WorkspaceAuthoringPeer {
protected:
    bool seed_spawn_points() const override { return true; }
};

TEST_F(WorkspaceAuthoringSpawnPeer, CaptureEditAndUndoRequireCurrentPeerGrant)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto second_peer = peer(second.stream);
    const WorkspaceAuthoringGrant denied{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&denied, 1}, error)) << error;
    const auto first_peer = peer(first.stream);
    const std::array selected{item->handle()};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.spawns = selected;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.spawns.assign(selected.begin(), selected.end());
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.spawns.size(), 1u);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    WorkspaceIntent edit;
    edit.store_token = first.context.store_token;
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = initial.assignments;
    edit.assignments.spawns[0].desired[0].orientation = 1.5f;
    auto forged = edit;
    forged.stream = second.stream;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].orientation, 0.5f);
    const auto accepted = outcome(0, edit);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(outcome(0, edit).outcome.commit, accepted.outcome.commit);
    const auto current = capture(0);
    ASSERT_EQ(current.assignments.spawns.size(), 1u);
    EXPECT_EQ(current.assignments.spawns[0].version, 2u);
    EXPECT_EQ(current.assignments.spawns[0].expected[0].orientation, 1.5f);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = first.context.store_token;
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    granted.spawns = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    granted.spawns = selected;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::objects().components().find_geometry(item->handle())->spawn_points[0].orientation, 0.5f);
}

TEST_F(WorkspaceAuthoringTest, VariableInsertCheckpointRetryAndUndoUseDurableOwner)
{
    const std::array slots{ScalarVariableTarget{item->handle(), "score", ScalarVariableType::integer}};
    auto admitted = grant();
    admitted.variables = slots;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, slots)) << error;
    ASSERT_EQ(request.assignments.variables.size(), 1u);
    EXPECT_FALSE(request.assignments.variables[0].values.expected_present);
    request.assignments.variables[0].values.desired_present = true;
    request.assignments.variables[0].values.desired.integer = 73;
    const auto original = source();
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_NE(kernel::objects().components().find_locals(item->handle()), nullptr);
    EXPECT_EQ(kernel::objects().components().find_locals(item->handle())->get_int("score"), 73);
    EXPECT_EQ(source(), original);
    const auto cut = store.commit_sequence();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(store.files_sequence(), cut);
    EXPECT_NE(source().find("score"), std::string::npos);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    ASSERT_EQ(entry->effects.variables.size(), 1u);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    ObjectAssignmentBatch restored;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, restored, error, {}, {}, slots)) << error;
    EXPECT_FALSE(restored.variables[0].values.expected_present);
    EXPECT_EQ(restored.variables[0].version, 3u);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(source().find("score"), std::string::npos);
}

TEST_F(WorkspaceAuthoringTest, VariableSqlFailureDoesNotPublishOrCreateLocals)
{
    const std::array slots{ScalarVariableTarget{item->handle(), "score", ScalarVariableType::integer}};
    auto admitted = grant();
    admitted.variables = slots;
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, slots)) << error;
    request.assignments.variables[0].values.desired_present = true;
    request.assignments.variables[0].values.desired.integer = 73;
    const auto original = source();
    const auto* original_locals = kernel::objects().components().find_locals(item->handle());
    sql("CREATE TRIGGER fail_variable BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_EQ(kernel::objects().components().find_locals(item->handle()), original_locals);
    EXPECT_EQ(source(), original);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringPeer, VariableWireGrantsSeparatePeersAndRecheckUndo)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const std::array slots{ScalarVariableTarget{item->handle(), "score", ScalarVariableType::integer}};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.variables = slots;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.variables.assign(slots.begin(), slots.end());
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.variables.size(), 1u);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    query.variables[0].type = ScalarVariableType::floating;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    query.variables[0].type = ScalarVariableType::integer;
    WorkspaceIntent edit;
    edit.store_token = first.context.store_token;
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = initial.assignments;
    edit.assignments.variables[0].values.desired_present = true;
    edit.assignments.variables[0].values.desired.integer = 73;
    auto forged = edit;
    forged.stream = second.stream;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto accepted = outcome(0, edit);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(outcome(0, edit).outcome.commit, accepted.outcome.commit);
    auto current = capture(0);
    ASSERT_EQ(current.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(current.assignments.variables.size(), 1u);
    EXPECT_EQ(current.assignments.variables[0].values.expected.integer, 73);
    EXPECT_EQ(current.assignments.variables[0].version, 2u);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = first.context.store_token;
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    granted.variables = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    granted.variables = slots;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    current = capture(0);
    ASSERT_EQ(current.status, WorkspaceCaptureStatus::ready);
    EXPECT_FALSE(current.assignments.variables[0].values.expected_present);
}

TEST_F(WorkspaceAuthoringTest, VariableDestinationsResolveTypedCollisionsWithoutMutation)
{
    auto* locals = kernel::objects().components().get_or_create_locals(item->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int("score", 7);
    locals->set_int("score_3", 9);
    const auto before = locals->to_json(SerializationProfile::instance);
    const std::array input{
        ScalarVariableTarget{item->handle(), "score", ScalarVariableType::integer},
        ScalarVariableTarget{item->handle(), "score", ScalarVariableType::integer},
        ScalarVariableTarget{item->handle(), "score", ScalarVariableType::string},
        ScalarVariableTarget{item->handle(), "free", ScalarVariableType::integer}};
    std::array<ScalarVariableTarget, 4> output;
    ASSERT_TRUE(resolve_workspace_variable_targets(input, output, error)) << error;
    EXPECT_EQ(output[0].name, "score_2");
    EXPECT_EQ(output[1].name, "score_4");
    EXPECT_EQ(output[2], input[2]);
    EXPECT_EQ(output[3], input[3]);
    EXPECT_EQ(locals->to_json(SerializationProfile::instance), before);
}

TEST_F(WorkspaceAuthoringTest, VariableDestinationFailuresPreserveWholeOutput)
{
    const ScalarVariableTarget valid{item->handle(), "free", ScalarVariableType::integer};
    std::array input{valid, valid};
    const std::array sentinel{ScalarVariableTarget{item->handle(), "sentinel"}, ScalarVariableTarget{item->handle(), "sentinel2"}};
    auto output = sentinel;
    for (const auto& invalid : {std::string{}, std::string{"bad\0name", 8}, std::string{"\xff"}, std::string(scalar_variable_text_limit + 1, 'a')}) {
        input[1].name = invalid;
        EXPECT_FALSE(resolve_workspace_variable_targets(input, output, error));
        EXPECT_FALSE(error.empty());
        EXPECT_EQ(output, sentinel);
    }
    input[1] = valid;
    input[1].owner = ObjectHandle{};
    EXPECT_FALSE(resolve_workspace_variable_targets(input, output, error));
    EXPECT_EQ(output, sentinel);
    EXPECT_FALSE(resolve_workspace_variable_targets(input, std::span{output}.first(1), error));
    EXPECT_EQ(output, sentinel);
    std::vector<ScalarVariableTarget> excessive(129, valid), result(129, sentinel[0]);
    EXPECT_FALSE(resolve_workspace_variable_targets(excessive, result, error));
    EXPECT_EQ(result, std::vector<ScalarVariableTarget>(129, sentinel[0]));
}

TEST_F(WorkspaceAuthoringTest, VariableDestinationMaximumNameRejectsOnlyWhenSuffixIsNeeded)
{
    const ScalarVariableTarget input{item->handle(), std::string(scalar_variable_text_limit, 'a')};
    ScalarVariableTarget output;
    ASSERT_TRUE(resolve_workspace_variable_targets({&input, 1}, {&output, 1}, error)) << error;
    EXPECT_EQ(output, input);
    auto* locals = kernel::objects().components().get_or_create_locals(item->handle());
    ASSERT_NE(locals, nullptr);
    locals->set_int(input.name, 7);
    EXPECT_FALSE(resolve_workspace_variable_targets({&input, 1}, {&output, 1}, error));
    EXPECT_EQ(output, input);
    EXPECT_EQ(locals->get_int(input.name), 7);
}

TEST_F(WorkspaceAuthoringPeer, NewVariableCaptureCannotWidenExactGrantsOrReserveNames)
{
    connect(0);
    const auto session = open_stream(0);
    const auto index = peer(session.stream);
    auto* locals = kernel::objects().components().get_or_create_locals(item->handle());
    ASSERT_NE(locals, nullptr);
    std::array slots{ScalarVariableTarget{item->handle(), "score"}, ScalarVariableTarget{item->handle(), "score_2"}};
    WorkspaceAuthoringGrant grant{session.stream, 41, 5};
    grant.variables = std::span{slots}.first(1);
    ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&grant, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.variables = {slots[0]};
    const auto capture = [&] {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(0, encoded);
        const auto bytes = receive_wire(0);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    auto initial = capture();
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent seed;
    seed.store_token = session.context.store_token;
    seed.stream = session.stream;
    seed.sequence = 1;
    seed.assignments = initial.assignments;
    seed.assignments.variables[0].values.desired_present = true;
    seed.assignments.variables[0].values.desired.integer = 7;
    ASSERT_EQ(outcome(0, seed).outcome.status, WorkspaceOutcomeStatus::committed);
    query.variable_new_names = {1};
    EXPECT_EQ(capture().status, WorkspaceCaptureStatus::denied);
    grant.variables = slots;
    ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&grant, 1}, error)) << error;
    const auto reply = capture();
    ASSERT_EQ(reply.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(reply.assignments.variables.size(), 1u);
    EXPECT_EQ(reply.assignments.variables[0].values.expected.name, "score_2");
    EXPECT_FALSE(reply.assignments.variables[0].values.expected_present);
    EXPECT_EQ(capture().assignments.variables, reply.assignments.variables);
    // Another accepted edit occupies the captured slot before this edit commits.
    auto concurrent = seed;
    concurrent.sequence = 2;
    concurrent.assignments = reply.assignments;
    concurrent.assignments.variables[0].values.desired_present = true;
    concurrent.assignments.variables[0].values.desired.integer = 99;
    ASSERT_EQ(outcome(0, concurrent).outcome.status, WorkspaceOutcomeStatus::committed);
    WorkspaceIntent edit;
    edit.store_token = session.context.store_token;
    edit.stream = session.stream;
    edit.sequence = 3;
    edit.assignments = reply.assignments;
    edit.assignments.variables[0].values.desired_present = true;
    edit.assignments.variables[0].values.desired.integer = 42;
    EXPECT_EQ(outcome(0, edit).outcome.status, WorkspaceOutcomeStatus::rejected);
    locals = kernel::objects().components().find_locals(item->handle());
    ASSERT_NE(locals, nullptr);
    EXPECT_EQ(locals->get_int("score_2"), 99);
    EXPECT_EQ(locals->get_int("score"), 7);
}

TEST_F(WorkspaceAuthoringPeer, TwoVariableClientsResolveCompetingNamesAndKeepPersonalUndoIndependent)
{
    connect(0);
    connect(1);
    const std::array sessions{open_stream(0), open_stream(1)};
    const std::array slots{ScalarVariableTarget{item->handle(), "score"}, ScalarVariableTarget{item->handle(), "score_2"}};
    for (size_t client = 0; client < sessions.size(); ++client) {
        const auto index = peer(sessions[client].stream);
        WorkspaceAuthoringGrant grant{sessions[client].stream, 41, 5};
        grant.variables = slots;
        ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&grant, 1}, error)) << error;
    }
    uint64_t request = 0;
    const auto capture = [&](size_t client, std::string name, bool create) {
        WorkspaceCaptureQuery query{++request, 41, 5};
        query.variables = {{item->handle(), std::move(name)}};
        if (create) { query.variable_new_names = {1}; }
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        EXPECT_EQ(reply.status, WorkspaceCaptureStatus::ready);
        return reply;
    };
    const auto first = capture(0, "score", true);
    const auto second = capture(1, "score", true);
    ASSERT_EQ(first.assignments.variables.size(), 1u);
    ASSERT_EQ(second.assignments.variables, first.assignments.variables);
    const auto edit = [&](size_t client, uint64_t sequence, const WorkspaceCaptureReply& baseline, int value) {
        WorkspaceIntent intent;
        intent.store_token = sessions[client].context.store_token;
        intent.stream = sessions[client].stream;
        intent.sequence = sequence;
        intent.assignments = baseline.assignments;
        intent.assignments.variables.at(0).values.desired_present = true;
        intent.assignments.variables.at(0).values.desired.integer = value;
        return intent;
    };
    const auto first_edit = edit(0, 1, first, 10);
    const auto first_result = outcome(0, first_edit);
    ASSERT_EQ(first_result.outcome.status, WorkspaceOutcomeStatus::committed);
    const auto stale_edit = edit(1, 1, second, 20);
    const auto rejected = outcome(1, stale_edit);
    ASSERT_EQ(rejected.outcome.status, WorkspaceOutcomeStatus::rejected);
    const auto retry = capture(1, "score", true);
    ASSERT_EQ(retry.assignments.variables.size(), 1u);
    EXPECT_EQ(retry.assignments.variables[0].values.expected.name, "score_2");
    ASSERT_EQ(outcome(1, edit(1, 2, retry, 20)).outcome.status, WorkspaceOutcomeStatus::committed);
    // Retrying the rejected request cannot silently choose a different name.
    EXPECT_EQ(outcome(1, stale_edit).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(outcome(0, first_edit).outcome.commit, first_result.outcome.commit);

    const auto compensate = [&](uint64_t sequence) {
        const auto* entry = owner.history()->find({sessions[0].stream, 1});
        EXPECT_NE(entry, nullptr);
        WorkspaceIntent intent;
        intent.store_token = sessions[0].context.store_token;
        intent.stream = sessions[0].stream;
        intent.sequence = sequence;
        intent.kind = WorkspaceIntentKind::compensate;
        intent.assignments.propsets.world = 41;
        intent.assignments.propsets.generation = 5;
        if (entry) { intent.compensation = {{sessions[0].stream, 1}, entry->transition, entry->phase}; }
        return outcome(0, intent);
    };
    ASSERT_EQ(compensate(2).outcome.status, WorkspaceOutcomeStatus::committed);
    const auto undone = capture(1, "score", false);
    ASSERT_EQ(undone.assignments.variables.size(), 1u);
    EXPECT_FALSE(undone.assignments.variables[0].values.expected_present);
    const auto other = capture(0, "score_2", false);
    ASSERT_EQ(other.assignments.variables.size(), 1u);
    EXPECT_EQ(other.assignments.variables[0].values.expected.integer, 20);
    ASSERT_EQ(outcome(1, edit(1, 3, other, 25)).outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(compensate(3).outcome.status, WorkspaceOutcomeStatus::committed);
    const auto restored = capture(1, "score", false);
    ASSERT_EQ(restored.assignments.variables.size(), 1u);
    EXPECT_EQ(restored.assignments.variables[0].values.expected.integer, 10);
    const auto preserved = capture(0, "score_2", false);
    ASSERT_EQ(preserved.assignments.variables.size(), 1u);
    EXPECT_EQ(preserved.assignments.variables[0].values.expected.integer, 25);
}

class WorkspaceInventoryAuthoringTest : public WorkspaceAuthoringTest {
    bool seed_inventory() const override { return true; }
};

TEST_F(WorkspaceInventoryAuthoringTest, PlacementCommitRetryUndoAndCheckpointUseExactGrants)
{
    const auto original = nlohmann::json::parse(source());
    auto& grid = item->inventory();
    const InventoryPlacementTarget selected{item->handle(), grid.items[0].item.as<ObjectHandle>()};
    auto admitted = grant();
    admitted.placements = {&selected, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    const auto missing = grant();
    EXPECT_FALSE(capture_workspace_assignments(owner, missing, {}, {}, request.assignments, error, {}, {}, {}, {&selected, 1}));
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {&selected, 1})) << error;
    ASSERT_EQ(request.assignments.placements.size(), 1u);
    const auto before = request.assignments.placements[0].expected;
    request.assignments.placements[0].desired.x = 2;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, 2u);
    const auto cut = store.commit_sequence();
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    auto expected = original;
    expected["items"][0]["components"]["inventory"][0]["position"] = {2, before.y};
    EXPECT_EQ(nlohmann::json::parse(source()), expected);
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = stream.number;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&undo, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, before.x);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source()), original);
}

TEST_F(WorkspaceInventoryAuthoringTest, FailedPlacementStorageDoesNotPublishNativeOrHistory)
{
    auto& grid = item->inventory();
    const auto original_rows = grid.items;
    const auto original_bits = grid.inventory_bitset;
    const auto original_source = source();
    const InventoryPlacementTarget selected{item->handle(), grid.items[0].item.as<ObjectHandle>()};
    auto admitted = grant();
    admitted.placements = {&selected, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {&selected, 1})) << error;
    request.assignments.placements[0].desired.x = 2;
    sql("CREATE TRIGGER fail_placement BEFORE INSERT ON recovery_records BEGIN SELECT RAISE(ABORT,'fixture failure'); END");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error));
    EXPECT_TRUE(std::ranges::equal(grid.items, original_rows));
    EXPECT_EQ(grid.inventory_bitset, original_bits);
    EXPECT_EQ(source(), original_source);
    EXPECT_EQ(owner.history()->find({stream.number, 1}), nullptr);
    EXPECT_TRUE(owner.fenced());
}

TEST_F(WorkspaceAuthoringPeer, RemovalCaptureGrantsSeparatePeersAndRevokeWithoutTransferringArchives)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.removals = {&target, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.removals = {target};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire{bytes};
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        if (reply.status == WorkspaceCaptureStatus::ready) { EXPECT_EQ(bytes.size(), 285u); }
        return reply;
    };
    const auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.removals.size(), 1u);
    EXPECT_EQ(baseline.removals[0].object, item->handle());
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    granted.removals = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const auto denied = capture(0);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.removals.empty());
    transport.toolset_text_authoring = true;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    auto& connection = transport.connections[first_peer];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    const auto scoped = capture(0);
    ASSERT_EQ(scoped.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(scoped.removals, baseline.removals);
    EXPECT_EQ(connection.authoring_fields.removals, query.removals);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    connection.subscriptions.rows.clear();
    --views.authority.roots[slot].pins;
    // Remembered comparison grants cannot replace a current toolset view scope.
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(store.commit_sequence(), 0);
}

TEST_F(WorkspaceAuthoringPeer, CombinedCaptureKeepsBothGrantsAndCommitsOneOperation)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const WorkspaceAreaMemberGrant target{root, item->handle()};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.removals = {&target, 1};
    const std::array tile_targets{TileFieldTarget{root, 0, 1}};
    granted.tiles = tile_targets;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.removals = {target};
    query.tile_grids = {{root, 1, 1, Resref{"authoring_tiles"}}};
    query.tiles.assign(tile_targets.begin(), tile_targets.end());
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire{bytes};
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        if (reply.status == WorkspaceCaptureStatus::ready) { EXPECT_LT(bytes.size(), 1024u); }
        return reply;
    };
    const auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.removals.size(), 1u);
    EXPECT_EQ(baseline.removals[0].object, item->handle());
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    granted.removals = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const auto denied = capture(0);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.removals.empty());
    transport.toolset_text_authoring = true;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    auto& connection = transport.connections[first_peer];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    const auto scoped = capture(0);
    ASSERT_EQ(scoped.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(scoped.removals, baseline.removals);
    EXPECT_EQ(connection.authoring_fields.removals, query.removals);
    EXPECT_EQ(connection.authoring_fields.tiles, query.tiles);
    query.tile_grids[0].width = 2;
    const auto invalid = capture(0);
    EXPECT_EQ(invalid.status, WorkspaceCaptureStatus::unavailable);
    EXPECT_TRUE(invalid.removals.empty());
    EXPECT_TRUE(invalid.assignments.tiles.fields.empty());
    EXPECT_EQ(connection.authoring_fields.removals, query.removals);
    EXPECT_EQ(connection.authoring_fields.tiles, query.tiles);
    query.tile_grids[0].width = 1;
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    WorkspaceIntent edit;
    edit.store_token = store.token();
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.kind = WorkspaceIntentKind::remove_members;
    edit.members = scoped.removals;
    edit.assignments = scoped.assignments;
    ASSERT_EQ(edit.assignments.tiles.fields.size(), 1u);
    ++edit.assignments.tiles.fields[0].desired;
    const auto result = outcome(0, edit);
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 0u);
    EXPECT_EQ(kernel::objects().get<Area>(root)->tiles[0].height, edit.assignments.tiles.fields[0].desired);
    EXPECT_EQ(store.commit_sequence(), 1);
}

TEST_F(WorkspaceAuthoringPeer, RemovalWireAcceptanceRejectsOtherPeerAndRevokesDetachedFieldGrants)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto handle = item->handle();
    const auto before = source();
    const WorkspaceAreaMemberGrant target{root, handle};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5, {}, selections};
    granted.removals = {&target, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.removals = {target};
    std::string encoded;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
    send_wire(0, encoded);
    const auto bytes = receive_wire(0);
    const std::string_view wire{bytes};
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&captured, 1}, error)) << error;
    ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent request;
    request.kind = WorkspaceIntentKind::remove_members;
    request.store_token = store.token();
    request.stream = first.stream;
    request.sequence = 1;
    request.assignments = captured.assignments;
    request.members = captured.removals;
    auto forged = request;
    forged.stream = second.stream;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0);
    ASSERT_FALSE(transport.connections[first_peer].authoring_fields.texts.empty());
    const auto accepted = outcome(0, request);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_TRUE(kernel::objects().valid(handle));
    EXPECT_TRUE(transport.connections[first_peer].authoring_fields.texts.empty());
    EXPECT_EQ(source(), before);
    EXPECT_EQ(outcome(0, request).outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(store.commit_sequence(), 1);
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    for (uint64_t sequence = 2; sequence <= 4; ++sequence) {
        const auto* entry = owner.history()->find({first.stream, 1});
        ASSERT_NE(entry, nullptr);
        request.sequence = sequence;
        request.compensation = {{first.stream, 1}, entry->transition, entry->phase};
        const auto reply = outcome(0, request);
        ASSERT_EQ(reply.outcome.status, WorkspaceOutcomeStatus::committed) << reply.outcome.diagnostic;
        const auto* area = kernel::objects().get<Area>(root);
        ASSERT_EQ(area->items.size(), sequence % 2 == 0 ? 1u : 0u);
        if (!area->items.empty()) { EXPECT_EQ(area->items.front()->handle(), handle); }
        EXPECT_EQ(outcome(0, request).outcome.commit, reply.outcome.commit);
    }
    const WorkspaceAuthoringGrant revoked{first.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&revoked, 1}, error)) << error;
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    request.sequence = 5;
    request.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    EXPECT_EQ(outcome(0, request).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(store.commit_sequence(), 4u);
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    request.sequence = 6;
    EXPECT_EQ(outcome(0, request).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
}

TEST_F(WorkspaceAuthoringPeer, DuplicateLostReplyRetriesWithoutCopiesAndCompensatesTheSameHandle)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto original = item->handle();
    const auto before = source();
    const auto count = kernel::objects().object_count();
    WorkspaceAreaMemberGrant target{root, original};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5, {}, selections};
    granted.removals = {&target, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.removals = {target};
    std::string encoded;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
    send_wire(0, encoded);
    const auto bytes = receive_wire(0);
    const std::string_view wire{bytes};
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&captured, 1}, error)) << error;
    ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent request;
    request.kind = WorkspaceIntentKind::duplicate_members;
    request.store_token = store.token();
    request.stream = first.stream;
    request.sequence = 1;
    request.assignments = captured.assignments;
    request.members = captured.removals;
    auto forged = request;
    forged.stream = second.stream;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 0);
    EXPECT_EQ(kernel::objects().object_count(), count);

    // Lose the application reply after the server has accepted the request.
    // Retrying must recover its receipt even after the source grant is revoked.
    (void)transmit(0, request);
    ASSERT_EQ(store.commit_sequence(), 1);
    const auto* area = kernel::objects().get<Area>(root);
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items.front()->handle(), original);
    const auto copy = area->items.back()->handle();
    EXPECT_NE(copy, original);
    EXPECT_NE(area->items.back()->uuid, item->uuid);
    EXPECT_FALSE(transport.connections[first_peer].authoring_fields.texts.empty());
    const WorkspaceAuthoringGrant revoked{first.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&revoked, 1}, error)) << error;
    const auto retried = outcome(0, request);
    ASSERT_EQ(retried.outcome.status, WorkspaceOutcomeStatus::committed) << retried.outcome.diagnostic;
    EXPECT_EQ(retried.outcome.commit, 1);
    EXPECT_EQ(store.commit_sequence(), 1);
    EXPECT_EQ(kernel::objects().object_count(), count + 1);
    ASSERT_EQ(area->items.size(), 2u);
    EXPECT_EQ(area->items.back()->handle(), copy);
    EXPECT_EQ(source(), before);
    EXPECT_EQ(store.files_sequence(), 0);

    target.object = copy;
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    for (int64_t sequence = 2; sequence <= 3; ++sequence) {
        const auto* entry = owner.history()->find({first.stream, 1});
        ASSERT_NE(entry, nullptr);
        request.sequence = sequence;
        request.compensation = {{first.stream, 1}, entry->transition, entry->phase};
        const auto accepted = outcome(0, request);
        ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
        ASSERT_EQ(area->items.size(), sequence == 2 ? 1u : 2u);
        EXPECT_EQ(area->items.front()->handle(), original);
        EXPECT_TRUE(kernel::objects().valid(copy));
        if (sequence == 3) { EXPECT_EQ(area->items.back()->handle(), copy); }
        EXPECT_EQ(outcome(0, request).outcome.commit, accepted.outcome.commit);
        EXPECT_EQ(store.commit_sequence(), sequence);
        EXPECT_EQ(kernel::objects().object_count(), count + 1);
    }
}

TEST_F(WorkspaceAuthoringPeer, RemovalCompensationRequiresRenewedLiveToolsetAreaScope)
{
    connect(0);
    const auto first = open_stream(0);
    const auto first_peer = peer(first.stream);
    transport.toolset_text_authoring = true;
    auto& connection = transport.connections[first_peer];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots,
                                   [&](const auto& row) { return row.source.object == root; })
        - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views;
    connection.subscriptions.grant.areas = {root};
    // Install the same admitted live scope used by the existing capture fixture.
    // This tests admission after renewal, not the client's resubscription UI.
    const auto renew = [&] {
        if (!connection.subscriptions.rows.empty()) { --views.authority.roots[slot].pins; }
        connection.subscriptions.rows.clear();
        ViewSubscription subscription;
        subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
        subscription.root = slot;
        subscription.phase = ViewInterestPhase::live;
        connection.subscriptions.rows.push_back(subscription);
        ++views.authority.roots[slot].pins;
    };
    renew();
    const auto handle = item->handle();
    WorkspaceCaptureQuery query{1, 41, 5};
    query.removals = {{root, handle}};
    std::string encoded;
    ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
    send_wire(0, encoded);
    const auto bytes = receive_wire(0);
    const std::string_view wire{bytes};
    WorkspaceCaptureReply captured;
    ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&captured, 1}, error)) << error;
    ASSERT_EQ(captured.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent request;
    request.kind = WorkspaceIntentKind::remove_members;
    request.store_token = store.token();
    request.stream = first.stream;
    request.sequence = 1;
    request.assignments = captured.assignments;
    request.members = captured.removals;
    const auto scoped_outcome = [&] {
        auto reply_bytes = transmit(0, request);
        for (size_t controls = 0; controls < view_interest_limit && reply_bytes.starts_with("RNVI"); ++controls) {
            const std::string_view control_wire = reply_bytes;
            ViewInterestMessage control;
            EXPECT_TRUE(decode_view_interests({&control_wire, 1}, {&control, 1}, error)) << error;
            EXPECT_EQ(control.op, ViewInterestOp::resync);
            reply_bytes = receive_wire(0);
        }
        const std::string_view outcome_wire = reply_bytes;
        WorkspaceOutcomeReply reply;
        EXPECT_TRUE(decode_workspace_outcomes({&outcome_wire, 1}, {&reply, 1})) << reply_bytes;
        EXPECT_EQ(reply.request.stream, request.stream);
        EXPECT_EQ(reply.request.sequence, request.sequence);
        return reply;
    };
    ASSERT_EQ(scoped_outcome().outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    request.kind = WorkspaceIntentKind::compensate;
    request.members.clear();
    const auto select = [&] {
        const auto* entry = owner.history()->find({first.stream, 1});
        EXPECT_NE(entry, nullptr);
        if (entry) { request.compensation = {{first.stream, 1}, entry->transition, entry->phase}; }
    };
    select();
    request.sequence = 2;
    EXPECT_EQ(scoped_outcome().outcome.status, WorkspaceOutcomeStatus::rejected);
    renew();
    request.sequence = 3;
    ASSERT_EQ(scoped_outcome().outcome.status, WorkspaceOutcomeStatus::committed);
    ASSERT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.front()->handle(), handle);
    select();
    renew();
    connection.subscriptions.rows.clear();
    --views.authority.roots[slot].pins;
    request.sequence = 4;
    EXPECT_EQ(scoped_outcome().outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::objects().get<Area>(root)->items.size(), 1u);
    renew();
    request.sequence = 5;
    EXPECT_EQ(scoped_outcome().outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(kernel::objects().get<Area>(root)->items.empty());
    EXPECT_EQ(store.commit_sequence(), 3u);
}

class WorkspaceInventoryPeer : public WorkspaceAuthoringPeer {
    bool seed_inventory() const override { return true; }
};

TEST_F(WorkspaceInventoryPeer, ExactPlacementGrantsSeparatePeersAndRecheckUndo)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    auto& grid = item->inventory();
    const InventoryPlacementTarget target{item->handle(), grid.items[0].item.as<ObjectHandle>()};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.placements = {&target, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.placements = {target};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.placements.size(), 1u);
    const auto before = initial.assignments.placements[0].expected;
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    // A later invalid peer grant must not revoke an earlier peer in the batch.
    const std::array peers{first_peer, second_peer};
    const std::array invalid_grants{WorkspaceAuthoringGrant{first.stream, 41, 5}, WorkspaceAuthoringGrant{first.stream, 41, 5}};
    EXPECT_FALSE(grant_transport_authoring(transport, peers, invalid_grants, error));
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent edit;
    edit.store_token = first.context.store_token;
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = initial.assignments;
    edit.assignments.placements[0].desired.x = 2;
    auto forged = edit;
    forged.stream = second.stream;
    EXPECT_EQ(outcome(1, forged).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(grid.items[0].pos_x, before.x);
    const auto accepted = outcome(0, edit);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, 2u);
    EXPECT_EQ(outcome(0, edit).outcome.commit, accepted.outcome.commit);
    const auto current = capture(0);
    ASSERT_EQ(current.status, WorkspaceCaptureStatus::ready);
    EXPECT_EQ(current.assignments.placements[0].version, initial.assignments.placements[0].version + 1);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = first.context.store_token;
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    granted.placements = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(grid.items[0].pos_x, 2u);
    granted.placements = {&target, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, before.x);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["components"]["inventory"][0]["position"], nlohmann::json::array({before.x, before.y}));
}

TEST_F(WorkspaceInventoryPeer, ToolsetPlacementScopeRenewsBeforeHistoryCompensation)
{
    transport.toolset_text_authoring = true;
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    auto& connection = transport.connections[peer(first.stream)];
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    connection.subscriptions.grant.capabilities = read_area_views | read_inventory_views;
    connection.subscriptions.grant.areas = {root};
    ViewSubscription subscription;
    subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
    subscription.root = slot;
    subscription.phase = ViewInterestPhase::live;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    auto& grid = item->inventory();
    const InventoryPlacementTarget target{item->handle(), grid.items[0].item.as<ObjectHandle>()};
    WorkspaceCaptureQuery query{1, 41, 5};
    query.placements = {target};
    const auto capture = [&](size_t client) {
        std::string bytes;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&bytes, 1}, error)) << error;
        send_wire(client, bytes);
        bytes = receive_wire(client);
        while (bytes.starts_with("RNVI")) {
            bytes = receive_wire(client);
        }
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    // An area alone does not grant descendants; an installed page supplies membership.
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    auto page = subscription;
    page.accepted.key.kind = ViewKind::inventory_pages;
    page.accepted.key.context.subscription = 2;
    page.inventory_members = {{target.item, target.owner}};
    page.observed = {target.owner, target.item};
    connection.subscriptions.rows.push_back(page);
    ++views.authority.roots[slot].pins;
    const auto baseline = capture(0);
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.assignments.placements.size(), 1u);
    WorkspaceIntent edit;
    edit.store_token = store.token();
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = baseline.assignments;
    edit.assignments.placements[0].desired.x = 2;
    ASSERT_EQ(outcome(0, edit).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    const auto* entry = owner.history()->find({first.stream, 1});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, entry->transition, entry->phase};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    ASSERT_TRUE(connection.subscriptions.rows.empty());
    subscription.accepted.key.context.subscription = 3;
    subscription.accepted.key.context.sequence = views.authority.sequence;
    connection.subscriptions.rows.push_back(subscription);
    ++views.authority.roots[slot].pins;
    page.accepted.key.context.subscription = 4;
    page.accepted.key.context.sequence = views.authority.sequence;
    connection.subscriptions.rows.push_back(page);
    ++views.authority.roots[slot].pins;
    // No new capture: compensation must reconstruct targets from history itself.
    undo.sequence = 3;
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, baseline.assignments.placements[0].expected.x);
    (void)second;
}

class WorkspaceInventoryTwoPeers : public WorkspaceInventoryPeer {
    size_t inventory_count() const override { return 2; }
};

TEST_F(WorkspaceInventoryTwoPeers, DisjointMovesAndPersonalUndoPreserveOtherPeer)
{
    connect(0);
    connect(1);
    const std::array sessions{open_stream(0), open_stream(1)};
    auto& grid = item->inventory();
    const auto original = nlohmann::json::parse(source());
    std::array<WorkspaceIntent, 2> edits;
    for (size_t client = 0; client < sessions.size(); ++client) {
        const InventoryPlacementTarget target{item->handle(), grid.items[client].item.as<ObjectHandle>()};
        const auto index = peer(sessions[client].stream);
        WorkspaceAuthoringGrant grant{sessions[client].stream, 41, 5};
        grant.placements = {&target, 1};
        ASSERT_TRUE(grant_transport_authoring(transport, {&index, 1}, {&grant, 1}, error)) << error;
        WorkspaceCaptureQuery query{1, 41, 5};
        query.placements = {target};
        std::string encoded;
        ASSERT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        ASSERT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        ASSERT_EQ(reply.status, WorkspaceCaptureStatus::ready);
        ASSERT_EQ(reply.assignments.placements.size(), 1u);
        auto& edit = edits[client];
        edit.store_token = sessions[client].context.store_token;
        edit.stream = sessions[client].stream;
        edit.sequence = 1;
        edit.assignments = reply.assignments;
        edit.assignments.placements[0].desired.x = uint16_t(client + 2);
    }
    for (size_t client = 0; client < sessions.size(); ++client) {
        ASSERT_EQ(outcome(client, edits[client]).outcome.status, WorkspaceOutcomeStatus::committed);
        EXPECT_EQ(grid.items[client].pos_x, client + 2);
    }
    const auto compensate = [&](size_t client, uint64_t sequence) {
        const auto* entry = owner.history()->find({sessions[client].stream, 1});
        EXPECT_NE(entry, nullptr);
        WorkspaceIntent intent;
        intent.store_token = sessions[client].context.store_token;
        intent.stream = sessions[client].stream;
        intent.sequence = sequence;
        intent.kind = WorkspaceIntentKind::compensate;
        intent.assignments.propsets.world = 41;
        intent.assignments.propsets.generation = 5;
        if (entry) { intent.compensation = {{sessions[client].stream, 1}, entry->transition, entry->phase}; }
        return outcome(client, intent);
    };
    ASSERT_EQ(compensate(0, 2).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, edits[0].assignments.placements[0].expected.x);
    EXPECT_EQ(grid.items[1].pos_x, 3u);
    ASSERT_EQ(compensate(0, 3).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, 2u);
    EXPECT_EQ(grid.items[1].pos_x, 3u);
    ASSERT_EQ(compensate(1, 2).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(grid.items[0].pos_x, 2u);
    EXPECT_EQ(grid.items[1].pos_x, edits[1].assignments.placements[0].expected.x);
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    auto expected = original;
    expected["items"][0]["components"]["inventory"][0]["position"][0] = 2;
    EXPECT_EQ(nlohmann::json::parse(source()), expected);
}

TEST_F(WorkspaceAuthoringTest, ScheduledCheckpointsCoalesceChangesAndIgnoreNoops)
{
    WorkspaceCheckpointStatus status = WorkspaceCheckpointStatus::waiting;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::clean);
    const auto original = source();
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    auto request = edit("First");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    request = edit("Second");
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 4000, status, error)) << error;
    const auto cut = store.commit_sequence();
    request = edit("Second");
    request.sequence = 3;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(store.commit_sequence(), cut);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 8999, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    EXPECT_EQ(source(), original);
    EXPECT_FALSE(maintain_workspace_checkpoints(owner, 8998, status, error));
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 9000, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::checkpointed);
    EXPECT_EQ(store.files_sequence(), cut);
    EXPECT_NE(source(), original);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 9001, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::clean);
}

TEST_F(WorkspaceAuthoringTest, ScheduledCheckpointAgeDoesNotDebounceForever)
{
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    WorkspaceCheckpointStatus status;
    for (uint64_t elapsed = 0; elapsed <= workspace_checkpoint_age_ms; elapsed += 4000) {
        auto request = edit(std::to_string(elapsed));
        request.sequence = elapsed / 4000 + 1;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_TRUE(maintain_workspace_checkpoints(owner, elapsed, status, error)) << error;
        EXPECT_EQ(status, elapsed == workspace_checkpoint_age_ms ? WorkspaceCheckpointStatus::checkpointed : WorkspaceCheckpointStatus::waiting);
    }
    EXPECT_EQ(store.files_sequence(), store.commit_sequence());
}

TEST_F(WorkspaceAuthoringTest, ManualCheckpointResetsScheduleNearClockLimit)
{
    auto admitted = grant();
    WorkspaceAuthoringResult result;
    WorkspaceCheckpointStatus status;
    auto request = edit("First");
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, UINT64_MAX - 10000, status, error)) << error;
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    request = edit("Second");
    request.sequence = 2;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, UINT64_MAX - 5000, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, UINT64_MAX, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::checkpointed);
}

class WorkspaceAuthoringBatch : public WorkspaceAuthoringTest {
protected:
    size_t document_count() const override { return workspace_file_limit; }
};

TEST_F(WorkspaceAuthoringBatch, ScheduledCheckpointPublishesFullDirtyDocumentBatch)
{
    std::vector<nlohmann::json> originals, expected;
    for (const auto& source : catalog.sources) {
        std::ifstream file{source.path};
        std::string bytes{std::istreambuf_iterator<char>{file}, {}};
        originals.push_back(nlohmann::json::parse(bytes));
        const auto position = bytes.find("Initial");
        ASSERT_NE(position, std::string::npos);
        ASSERT_EQ(bytes.find("Initial", position + 1), std::string::npos);
        bytes.replace(position, 7, "Changed");
        expected.push_back(nlohmann::json::parse(bytes));
    }
    auto admitted = grant();
    auto request = edit("Changed");
    ASSERT_EQ(request.assignments.localized.size(), workspace_file_limit);
    for (auto& row : request.assignments.localized) {
        row.desired = "Changed";
    }
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    const auto cut = store.commit_sequence();
    ASSERT_GT(cut, store.files_sequence());
    WorkspaceCheckpointStatus status;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms - 1, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    for (size_t i = 0; i < catalog.sources.size(); ++i) {
        std::ifstream file{catalog.sources[i].path};
        EXPECT_EQ(nlohmann::json::parse(file), originals[i]) << i;
    }
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::checkpointed);
    EXPECT_EQ(store.files_sequence(), cut);
    for (size_t i = 0; i < catalog.sources.size(); ++i) {
        std::ifstream file{catalog.sources[i].path};
        EXPECT_EQ(nlohmann::json::parse(file), expected[i]) << i;
    }
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms + 1, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::clean);
}

TEST_F(WorkspaceAuthoringBatch, ScheduledConflictPreservesEntireBatchUntilExplicitRecovery)
{
    std::vector<std::string> originals;
    std::vector<nlohmann::json> expected;
    for (const auto& source : catalog.sources) {
        std::ifstream file{source.path, std::ios::binary};
        originals.emplace_back(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
        auto bytes = originals.back();
        const auto position = bytes.find("Initial");
        ASSERT_NE(position, std::string::npos);
        ASSERT_EQ(bytes.find("Initial", position + 1), std::string::npos);
        bytes.replace(position, 7, "Changed");
        expected.push_back(nlohmann::json::parse(bytes));
    }
    auto admitted = grant();
    auto request = edit("Changed");
    ASSERT_EQ(request.assignments.localized.size(), workspace_file_limit);
    for (auto& row : request.assignments.localized) {
        row.desired = "Changed";
    }
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    const auto cut = store.commit_sequence();
    const auto written = store.files_sequence();
    const auto generation = catalog.generation;
    WorkspaceCheckpointStatus status;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    auto external = originals.back();
    external.replace(external.find("Initial"), 7, "Outside");
    const auto modified = fs::last_write_time(catalog.sources.back().path);
    write(catalog.sources.back().path, external);
    // Metadata equality must not bypass the full-byte conflict check.
    fs::last_write_time(catalog.sources.back().path, modified);
    EXPECT_FALSE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error));
    EXPECT_NE(error.find("External change conflicts with pending file"), std::string::npos) << error;
    EXPECT_NE(error.find(catalog.resources.back().path), std::string::npos) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    EXPECT_TRUE(owner.fenced());
    EXPECT_EQ(catalog.generation, generation);
    EXPECT_EQ(store.commit_sequence(), cut);
    EXPECT_EQ(store.pending_sequence(), cut);
    EXPECT_EQ(store.files_sequence(), written);
    for (size_t i = 0; i < catalog.sources.size(); ++i) {
        std::ifstream file{catalog.sources[i].path, std::ios::binary};
        const std::string bytes{std::istreambuf_iterator<char>{file}, {}};
        EXPECT_EQ(bytes, i + 1 == originals.size() ? external : originals[i]) << i;
    }
    // Explicit operator resolution in this isolated fixture: restore the exact
    // baseline. Reopening must then finish the already-durable pending batch.
    write(catalog.sources.back().path, originals.back());
    store.close();
    ASSERT_TRUE(store.open(project, error)) << error;
    EXPECT_EQ(store.files_sequence(), cut);
    EXPECT_EQ(store.pending_sequence(), 0);
    for (size_t i = 0; i < catalog.sources.size(); ++i) {
        std::ifstream file{catalog.sources[i].path};
        EXPECT_EQ(nlohmann::json::parse(file), expected[i]) << i;
    }
}

TEST_F(WorkspaceAuthoringTest, ScheduledMetadataConflictReportsResourceAndAllowsExplicitResolution)
{
    const auto original = source();
    const auto modified = fs::last_write_time(catalog.sources[0].path);
    auto admitted = grant();
    auto request = edit("Changed");
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed);
    const auto cut = store.commit_sequence();
    const auto written = store.files_sequence();
    WorkspaceCheckpointStatus status;
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, 0, status, error)) << error;
    write(catalog.sources[0].path, original + "\n");
    EXPECT_FALSE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms, status, error));
    // Check the primary message too: remote outcomes may omit local breadcrumbs.
    const auto message = error.substr(0, error.find('\n'));
    EXPECT_NE(message.find(catalog.resources[0].path), std::string::npos) << error;
    EXPECT_NE(message.find("expected " + std::to_string(original.size()) + " bytes"), std::string::npos) << error;
    EXPECT_NE(message.find("found " + std::to_string(original.size() + 1)), std::string::npos) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::waiting);
    EXPECT_FALSE(owner.fenced());
    EXPECT_EQ(store.pending_sequence(), 0);
    EXPECT_EQ(store.files_sequence(), written);
    EXPECT_EQ(store.commit_sequence(), cut);
    EXPECT_EQ(source(), original + "\n");
    write(catalog.sources[0].path, original);
    fs::last_write_time(catalog.sources[0].path, modified);
    ASSERT_TRUE(maintain_workspace_checkpoints(owner, workspace_checkpoint_quiet_ms + 1, status, error)) << error;
    EXPECT_EQ(status, WorkspaceCheckpointStatus::checkpointed);
    EXPECT_EQ(store.files_sequence(), cut);
    auto expected = original;
    const auto position = expected.find("Initial");
    ASSERT_NE(position, std::string::npos);
    expected.replace(position, 7, "Changed");
    EXPECT_EQ(nlohmann::json::parse(source()), nlohmann::json::parse(expected));
}

TEST_F(WorkspaceAuthoringTest, WholeArrayCapturesRequireExplicitGrantsAndPreserveOutput)
{
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "history", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    auto admitted = grant();
    ObjectAssignmentBatch output;
    output.propsets.world = 999;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, output, error, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output.propsets.world, 999u);
    admitted.arrays = {&selected, 1};
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, selections, output, error, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    ASSERT_EQ(output.arrays.fields.size(), 1u);
    EXPECT_EQ(output.arrays.fields[0].target, selected);
    EXPECT_EQ(output.arrays.fields[0].version, 1u);
    EXPECT_EQ(output.arrays.fields[0].before_count, 0u);
    EXPECT_EQ(output.arrays.fields[0].after_count, 0u);
    EXPECT_FALSE(output.localized.empty());
    const auto preserved = output;
    ++admitted.generation;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, output, error, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output, preserved);
    --admitted.generation;
    const PropsetRequestedField overlap{selected, 0, 1};
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {&overlap, 1}, {}, output, error, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output, preserved);
}

TEST_F(WorkspaceAuthoringPeer, ConcurrentWholeArraysRejectStaleEditsAndProtectPersonalUndo)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "history", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.arrays = {&selected, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    auto other = granted;
    other.stream = second.stream;
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&other, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.arrays = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    const auto first_baseline = capture(0);
    const auto second_baseline = capture(1);
    ASSERT_EQ(first_baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(second_baseline.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent edit;
    edit.store_token = store.token();
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = first_baseline.assignments;
    edit.assignments.arrays.desired.integers = {5, 2, 5};
    edit.assignments.arrays.fields[0].after_count = 3;
    ASSERT_EQ(outcome(0, edit).outcome.status, WorkspaceOutcomeStatus::committed);
    edit.stream = second.stream;
    edit.assignments = second_baseline.assignments;
    edit.assignments.arrays.desired.integers = {8, 8};
    edit.assignments.arrays.fields[0].after_count = 2;
    EXPECT_EQ(outcome(1, edit).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(capture(1).assignments.arrays.expected.integers, (std::vector<int32_t>{5, 2, 5}));
    edit.sequence = 2;
    edit.assignments = capture(1).assignments;
    edit.assignments.arrays.desired.integers = {8, 8};
    edit.assignments.arrays.fields[0].after_count = 2;
    ASSERT_EQ(outcome(1, edit).outcome.status, WorkspaceOutcomeStatus::committed);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(capture(0).assignments.arrays.expected.integers, (std::vector<int32_t>{8, 8}));
    undo.stream = second.stream;
    undo.sequence = 3;
    undo.compensation = {{second.stream, 2}, 2, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(1, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(capture(0).assignments.arrays.expected.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(store.commit_sequence(), 3u);
}

TEST_F(WorkspaceAuthoringPeer, WholeArrayCapturesSeparatePeersAndHonorRevocation)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "history", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.arrays = {&selected, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.arrays = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.arrays.fields.size(), 1u);
    EXPECT_EQ(initial.assignments.arrays.fields[0].target, selected);
    EXPECT_EQ(initial.assignments.arrays.fields[0].version, 1u);
    EXPECT_EQ(initial.assignments.arrays.fields[0].before_count, 0u);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    ++query.generation;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    --query.generation;
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = initial.assignments;
    input.assignments.arrays.desired.integers = {5, 2, 5};
    input.assignments.arrays.fields[0].after_count = 3;
    const auto accepted = outcome(0, input);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    EXPECT_EQ(outcome(0, input).outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(capture(0).assignments.arrays.expected.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(nlohmann::json::parse(transmit(1, input))["status"], "forbidden");
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(capture(0).assignments.arrays.expected.integers.empty());
    granted.arrays = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const auto denied = capture(0);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.assignments.arrays.fields.empty());
    undo.sequence = 3;
    undo.compensation = {{first.stream, 1}, 2, ObjectHistoryPhase::undone};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 2u);
}

TEST_F(WorkspaceAuthoringTest, WholeArrayEditsValidatePolicyAndSupportUndoRedo)
{
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "history", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    auto admitted = grant();
    admitted.arrays = {&selected, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    request.assignments.arrays.desired.integers = {5, 2, 5};
    request.assignments.arrays.fields[0].after_count = 3;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    request.kind = WorkspaceIntentKind::compensate;
    request.assignments = {};
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    for (int64_t sequence = 2; sequence <= 3; ++sequence) {
        const auto* entry = owner.history()->find({stream.number, 1});
        ASSERT_NE(entry, nullptr);
        request.sequence = sequence;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ObjectAssignmentBatch captured;
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, captured, error, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
        EXPECT_EQ(captured.arrays.expected.integers, sequence == 2 ? std::vector<int32_t>{} : (std::vector<int32_t>{5, 2, 5}));
    }
    request.kind = WorkspaceIntentKind::assign;
    request.compensation = {};
    request.sequence = 4;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    request.assignments.arrays.desired.integers[0] = -1;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("negative history value"), std::string::npos);
    ObjectAssignmentBatch captured;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, captured, error, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    EXPECT_EQ(captured.arrays.expected.integers, (std::vector<int32_t>{5, 2, 5}));
}

TEST_F(WorkspaceAuthoringTest, RecordCollectionCapturesRequireExplicitGrantsAndPreserveOutput)
{
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    auto admitted = grant();
    ObjectAssignmentBatch output;
    output.propsets.world = 999;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, output, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output.propsets.world, 999u);
    admitted.records = {&selected, 1};
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, selections, output, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    ASSERT_EQ(output.records.fields.size(), 1u);
    EXPECT_EQ(output.records.fields[0].target, selected);
    EXPECT_EQ(output.records.fields[0].version, 1u);
    EXPECT_EQ(output.records.fields[0].expected.count, 0u);
    EXPECT_EQ(output.records.fields[0].desired.count, 0u);
    EXPECT_FALSE(output.localized.empty());
    const auto preserved = output;
    ++admitted.generation;
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {}, {}, output, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output, preserved);
    --admitted.generation;
    const PropsetRequestedField overlap{selected, 0, 1};
    EXPECT_FALSE(capture_workspace_assignments(owner, admitted, {&overlap, 1}, {}, output, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1}));
    EXPECT_EQ(output, preserved);
}

TEST_F(WorkspaceAuthoringPeer, ConcurrentRecordCollectionsRejectStaleEditsAndProtectPersonalUndo)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.records = {&selected, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    auto other = granted;
    other.stream = second.stream;
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&other, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.records = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    const auto first_baseline = capture(0);
    const auto second_baseline = capture(1);
    ASSERT_EQ(first_baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(second_baseline.status, WorkspaceCaptureStatus::ready);
    WorkspaceIntent edit;
    edit.store_token = store.token();
    edit.stream = first.stream;
    edit.sequence = 1;
    edit.assignments = first_baseline.assignments;
    edit.assignments.records.fields[0].desired.integers = {5, 2, 5};
    edit.assignments.records.fields[0].desired.total = edit.assignments.records.fields[0].desired.count = 3;
    ASSERT_EQ(outcome(0, edit).outcome.status, WorkspaceOutcomeStatus::committed);
    edit.stream = second.stream;
    edit.assignments = second_baseline.assignments;
    edit.assignments.records.fields[0].desired.integers = {8, 8};
    edit.assignments.records.fields[0].desired.total = edit.assignments.records.fields[0].desired.count = 2;
    EXPECT_EQ(outcome(1, edit).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(capture(1).assignments.records.fields[0].expected.integers, (std::vector<int32_t>{5, 2, 5}));
    edit.sequence = 2;
    edit.assignments = capture(1).assignments;
    edit.assignments.records.fields[0].desired.integers = {8, 8};
    edit.assignments.records.fields[0].desired.total = edit.assignments.records.fields[0].desired.count = 2;
    ASSERT_EQ(outcome(1, edit).outcome.status, WorkspaceOutcomeStatus::committed);
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(capture(0).assignments.records.fields[0].expected.integers, (std::vector<int32_t>{8, 8}));
    undo.stream = second.stream;
    undo.sequence = 3;
    undo.compensation = {{second.stream, 2}, 2, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(1, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(capture(0).assignments.records.fields[0].expected.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(store.commit_sequence(), 3u);
}

TEST_F(WorkspaceAuthoringPeer, RecordCollectionCapturesSeparatePeersAndHonorRevocation)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.records = {&selected, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5};
    query.records = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire = bytes;
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.records.fields.size(), 1u);
    EXPECT_EQ(initial.assignments.records.fields[0].target, selected);
    EXPECT_EQ(initial.assignments.records.fields[0].version, 1u);
    EXPECT_EQ(initial.assignments.records.fields[0].expected.count, 0u);
    EXPECT_EQ(capture(1).status, WorkspaceCaptureStatus::denied);
    ++query.generation;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    --query.generation;
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = initial.assignments;
    input.assignments.records.fields[0].desired.integers = {5, 2, 5};
    input.assignments.records.fields[0].desired.total = input.assignments.records.fields[0].desired.count = 3;
    const auto accepted = outcome(0, input);
    ASSERT_EQ(accepted.outcome.status, WorkspaceOutcomeStatus::committed) << accepted.outcome.diagnostic;
    EXPECT_EQ(outcome(0, input).outcome.commit, accepted.outcome.commit);
    EXPECT_EQ(capture(0).assignments.records.fields[0].expected.integers, (std::vector<int32_t>{5, 2, 5}));
    EXPECT_EQ(nlohmann::json::parse(transmit(1, input))["status"], "forbidden");
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = first.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets.world = 41;
    undo.assignments.propsets.generation = 5;
    undo.compensation = {{first.stream, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_TRUE(capture(0).assignments.records.fields[0].expected.integers.empty());
    granted.records = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const auto denied = capture(0);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.assignments.records.fields.empty());
    undo.sequence = 3;
    undo.compensation = {{first.stream, 1}, 2, ObjectHistoryPhase::undone};
    EXPECT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(store.commit_sequence(), 2u);
}

TEST_F(WorkspaceAuthoringTest, RecordCollectionEditsValidatePolicyAndSupportUndoRedo)
{
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetGrantedField selected{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    auto admitted = grant();
    admitted.records = {&selected, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    request.assignments.records.fields[0].desired.integers = {5, 2, 5};
    request.assignments.records.fields[0].desired.total = request.assignments.records.fields[0].desired.count = 3;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    const auto locked = kernel::runtime().execute_script("workspace_authoring_test.profile", "set_record_edits_locked", {smalls::Value::make_bool(true)});
    ASSERT_TRUE(locked.ok()) << locked.error_message;
    request.kind = WorkspaceIntentKind::compensate;
    request.assignments = {};
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    for (int64_t sequence = 2; sequence <= 3; ++sequence) {
        const auto* entry = owner.history()->find({stream.number, 1});
        ASSERT_NE(entry, nullptr);
        request.sequence = sequence;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ObjectAssignmentBatch captured;
        ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, captured, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
        EXPECT_EQ(captured.records.fields[0].expected.integers, sequence == 2 ? std::vector<int32_t>{} : (std::vector<int32_t>{5, 2, 5}));
    }
    request.kind = WorkspaceIntentKind::assign;
    request.compensation = {};
    request.sequence = 4;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, request.assignments, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    request.assignments.records.fields[0].desired.integers[0] = 6;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("forward record edits locked"), std::string::npos);
    const auto unlocked = kernel::runtime().execute_script("workspace_authoring_test.profile", "set_record_edits_locked", {smalls::Value::make_bool(false)});
    ASSERT_TRUE(unlocked.ok()) << unlocked.error_message;
    request.sequence = 5;
    request.assignments.records.fields[0].desired.integers[0] = -1;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_NE(result.outcome.diagnostic.find("negative record value"), std::string::npos);
    ObjectAssignmentBatch captured;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {}, {}, captured, error, {}, {}, {}, {}, {}, {}, {}, {}, {&selected, 1})) << error;
    EXPECT_EQ(captured.records.fields[0].expected.integers, (std::vector<int32_t>{5, 2, 5}));
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    const auto saved = nlohmann::json::parse(source());
    EXPECT_EQ(saved["items"][0]["workspace_authoring_test.propsets.State"]["records"],
        nlohmann::json::parse(R"([{"key":5},{"key":2},{"key":5}])"));
    EXPECT_EQ(store.files_sequence(), store.commit_sequence());
}

TEST_F(WorkspaceAuthoringPeer, DependencyCaptureRequiresPeerGrantAndGuardsWireEdits)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "value", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetRequestedField selected{{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    WorkspaceAuthoringGrant granted{first.stream, 41, 5, {&selected, 1}, selections};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    WorkspaceAuthoringGrant missing{second.stream, 41, 5, {}, selections};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&missing, 1}, error)) << error;
    WorkspaceCaptureQuery query{1, 41, 5, {}, {{item->handle(), "label", 0}}};
    query.dependencies = {selected};
    const auto capture = [&](size_t client) {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(client, encoded);
        const auto bytes = receive_wire(client);
        const std::string_view wire{bytes};
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << error;
        return reply;
    };
    const auto initial = capture(0);
    ASSERT_EQ(initial.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(initial.assignments.dependencies.fields.size(), 1u);
    EXPECT_EQ(initial.assignments.dependencies.fields[0].target, selected.target);
    EXPECT_EQ(initial.assignments.dependencies.versions, (std::vector<uint64_t>{1}));
    const auto denied = capture(1);
    EXPECT_EQ(denied.status, WorkspaceCaptureStatus::denied);
    EXPECT_TRUE(denied.assignments.dependencies.fields.empty());
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = first.stream;
    input.sequence = 1;
    input.assignments = initial.assignments;
    input.assignments.localized[0].desired = "Dependency guarded";
    auto stale = input;
    ++stale.assignments.dependencies.expected.integers[0];
    EXPECT_EQ(outcome(0, stale).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(item->name.get(LanguageID::english), "Initial");
    input.sequence = 2;
    EXPECT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(item->name.get(LanguageID::english), "Dependency guarded");
    granted.primitives = {};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    EXPECT_EQ(capture(0).status, WorkspaceCaptureStatus::denied);
    EXPECT_EQ(store.commit_sequence(), 1);
}

TEST_F(WorkspaceAuthoringPeer, ToolsetDependencyCaptureAndCompensationRequireLiveScope)
{
    transport.toolset_text_authoring = true;
    connect(0);
    const auto opened_stream = open_stream(0);
    const auto peer_index = peer(opened_stream.stream);
    const auto slot = uint32_t(std::ranges::find_if(views.authority.roots, [&](const auto& row) { return row.source.object == root; }) - views.authority.roots.begin());
    ASSERT_LT(slot, views.authority.roots.size());
    const auto live_scope = [&] {
        auto& connection = transport.connections[peer_index];
        connection.subscriptions.grant.capabilities = read_area_views;
        connection.subscriptions.grant.areas = {root};
        ViewSubscription subscription;
        subscription.accepted = {ViewInterestOp::accepted, {ViewKind::area, {41, 1, views.authority.sequence}}, 1, root};
        subscription.root = slot;
        subscription.phase = ViewInterestPhase::live;
        connection.subscriptions.rows = {subscription};
        views.authority.roots[slot].pins = 1;
    };
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "value", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetRequestedField selected{{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1};
    kernel::runtime().get_or_create_propset_ref(kernel::runtime().type_id("workspace_authoring_test.propsets.State", false), item->handle());
    WorkspaceCaptureQuery query{1, 41, 5, {}, {{item->handle(), "label", 0}}};
    query.dependencies = {selected};
    const auto capture = [&] {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_capture_queries({&query, 1}, {&encoded, 1}, error)) << error;
        send_wire(0, encoded);
        auto bytes = receive_wire(0);
        while (bytes.starts_with("RNVI")) {
            bytes = receive_wire(0);
        }
        const std::string_view wire{bytes};
        WorkspaceCaptureReply reply;
        EXPECT_TRUE(decode_workspace_capture_replies({&wire, 1}, {&reply, 1}, error)) << bytes << error;
        return reply;
    };
    EXPECT_EQ(capture().status, WorkspaceCaptureStatus::denied);
    live_scope();
    const auto baseline = capture();
    ASSERT_EQ(baseline.status, WorkspaceCaptureStatus::ready);
    ASSERT_EQ(baseline.assignments.dependencies.fields.size(), 1u);
    WorkspaceIntent input;
    input.store_token = store.token();
    input.stream = opened_stream.stream;
    input.sequence = 1;
    input.assignments = baseline.assignments;
    input.assignments.localized[0].desired = "Scoped guarded edit";
    ASSERT_EQ(outcome(0, input).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(capture().status, WorkspaceCaptureStatus::denied); // Invalidated cut cannot authorize.
    WorkspaceIntent undo;
    undo.store_token = store.token();
    undo.stream = opened_stream.stream;
    undo.sequence = 2;
    undo.kind = WorkspaceIntentKind::compensate;
    undo.assignments.propsets = {41, 5};
    undo.compensation = {{opened_stream.stream, 1}, 1, ObjectHistoryPhase::applied};
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Scoped guarded edit");
    live_scope();
    undo.sequence = 3;
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Initial");
    live_scope();
    undo.sequence = 4;
    undo.compensation.transition = 3;
    undo.compensation.phase = ObjectHistoryPhase::undone;
    ASSERT_EQ(outcome(0, undo).outcome.status, WorkspaceOutcomeStatus::committed);
    EXPECT_EQ(kernel::strings().get_authored(item->name, LanguageID::english), "Scoped guarded edit");
}

namespace {
class WorkspaceAuthoringDerivedRecords : public WorkspaceAuthoringTest {
    bool seed_records() const override { return true; }
};
}

TEST_F(WorkspaceAuthoringDerivedRecords, DerivedCleanupCommitsCompensatesChecksGrantsAndCheckpoints)
{
    ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "enable_record_cleanup").ok());
    const auto& schemas = views.authority.propset_bindings.manifest().schemas;
    const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
    ASSERT_NE(schema, schemas.end());
    const auto field = std::ranges::find(schema->fields, "value", &PropsetSchemaField::name);
    ASSERT_NE(field, schema->fields.end());
    const PropsetRequestedField selected{{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1};
    const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
    kernel::runtime().get_or_create_propset_ref(type, item->handle());
    const auto live_records = [&] {
        nlohmann::json value;
        EXPECT_TRUE(object_to_component_propset_json(item, value, &kernel::runtime(), SerializationProfile::blueprint));
        return value["workspace_authoring_test.propsets.State"]["records"];
    };
    const auto before = nlohmann::json::parse(source())["items"][0]["workspace_authoring_test.propsets.State"]["records"];
    const auto record_field = std::ranges::find(schema->fields, "records", &PropsetSchemaField::name);
    ASSERT_NE(record_field, schema->fields.end());
    const PropsetGrantedField record_grant{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(record_field - schema->fields.begin() + 1)};
    auto admitted = grant();
    admitted.primitives = {&selected, 1};
    admitted.records = {&record_grant, 1};
    WorkspaceIntent request;
    request.store_token = store.token();
    request.stream = stream.number;
    request.sequence = 1;
    ASSERT_TRUE(capture_workspace_assignments(owner, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
    request.assignments.propsets.desired.integers[0] = 99;
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    EXPECT_EQ(live_records(), nlohmann::json::array({before[1]}));
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
    EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["workspace_authoring_test.propsets.State"]["records"], nlohmann::json::array({before[1]}));
    request.kind = WorkspaceIntentKind::compensate;
    request.assignments = {};
    request.assignments.propsets.world = 41;
    request.assignments.propsets.generation = 5;
    request.sequence = 2;
    const auto* entry = owner.history()->find({stream.number, 1});
    ASSERT_NE(entry, nullptr);
    request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
    auto denied = admitted;
    denied.primitives = {};
    ASSERT_TRUE(accept_workspace_intents(owner, {&denied, 1}, {&request, 1}, {&result, 1}, error)) << error;
    EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(live_records(), nlohmann::json::array({before[1]}));
    for (int64_t sequence = 3; sequence <= 4; ++sequence) {
        entry = owner.history()->find({stream.number, 1});
        ASSERT_NE(entry, nullptr);
        request.sequence = sequence;
        request.compensation = {{stream.number, 1}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        const auto expected = sequence == 3 ? before : nlohmann::json::array({before[1]});
        EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["workspace_authoring_test.propsets.State"]["records"], expected);
    }
}

TEST_F(WorkspaceAuthoringTest, DurableReplayAcceptsRetainedUndoOfPrePolicyAuthoredValue)
{
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    {
        WorkspaceAuthoring crashed;
        ASSERT_TRUE(initialize_workspace_authoring(store, project, views, catalog, transport, crashed, error)) << error;
        const auto& schemas = views.authority.propset_bindings.manifest().schemas;
        const auto schema = std::ranges::find(schemas, "workspace_authoring_test.propsets.State", &PropsetSchema::name);
        ASSERT_NE(schema, schemas.end());
        const auto field = std::ranges::find(schema->fields, "value", &PropsetSchemaField::name);
        ASSERT_NE(field, schema->fields.end());
        const PropsetRequestedField selected{{item->handle(), uint32_t(schema - schemas.begin() + 1), uint32_t(field - schema->fields.begin() + 1)}, 0, 1};
        const auto type = kernel::runtime().type_id("workspace_authoring_test.propsets.State", false);
        kernel::runtime().get_or_create_propset_ref(type, item->handle());
        auto admitted = grant();
        admitted.primitives = {&selected, 1};

        // 1. Author value = 7 before the profile rejects forward edits setting 7, and checkpoint it as the baseline.
        WorkspaceIntent request;
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 1;
        ASSERT_TRUE(capture_workspace_assignments(crashed, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
        request.assignments.propsets.desired.integers[0] = 7;
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(crashed, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_TRUE(checkpoint_workspace_authoring(crashed, error)) << error;
        ASSERT_EQ(nlohmann::json::parse(source())["items"][0]["workspace_authoring_test.propsets.State"]["value"], 7);

        // 2. Activate forward-edit policy rejecting new edits setting value = 7.
        ASSERT_TRUE(kernel::runtime().execute_script("workspace_authoring_test.profile", "set_reject_value_seven",
                                         {smalls::Value::make_bool(true)})
                .ok());

        // 3. Edit 7 -> 9 succeeds.
        request = {};
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 2;
        ASSERT_TRUE(capture_workspace_assignments(crashed, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
        ASSERT_EQ(request.assignments.propsets.expected.integers[0], 7);
        request.assignments.propsets.desired.integers[0] = 9;
        ASSERT_TRUE(accept_workspace_intents(crashed, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;

        // 4. Forward edit 9 -> 7 is rejected by profile policy.
        request = {};
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 3;
        ASSERT_TRUE(capture_workspace_assignments(crashed, admitted, {&selected, 1}, {}, request.assignments, error)) << error;
        ASSERT_EQ(request.assignments.propsets.expected.integers[0], 9);
        request.assignments.propsets.desired.integers[0] = 7;
        ASSERT_TRUE(accept_workspace_intents(crashed, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        EXPECT_EQ(result.outcome.status, WorkspaceOutcomeStatus::rejected);
        EXPECT_NE(result.outcome.diagnostic.find("forward edit to 7 rejected"), std::string::npos);

        // 5. Retained undo 9 -> 7 succeeds and stays uncheckpointed in the durable journal.
        const auto* entry = crashed.history()->find({stream.number, 2});
        ASSERT_NE(entry, nullptr);
        request = {};
        request.store_token = store.token();
        request.stream = stream.number;
        request.sequence = 4;
        request.kind = WorkspaceIntentKind::compensate;
        request.assignments.propsets = {41, 5};
        request.compensation = {{stream.number, 2}, entry->transition, entry->phase};
        ASSERT_TRUE(accept_workspace_intents(crashed, {&admitted, 1}, {&request, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_GT(store.commit_sequence(), store.files_sequence());
        // Drop `crashed` without checkpointing to simulate crash before checkpoint.
    }

    // 6. Reopen the store for recovery and replay the durable journal under the active policy.
    for (auto& allocation : views.allocations) {
        allocation.authoring_retained = false;
    }
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    store.close();

    WorkspaceStore recovered;
    ASSERT_TRUE(recovered.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(recovered.fenced());
    ASSERT_GT(recovered.commit_sequence(), recovered.files_sequence());
    kernel::resman().unfreeze();
    write(project / "module.ifo.json", "{}");
    ASSERT_TRUE(kernel::resman().load_module(project));
    catalog.container = kernel::resman().module_container();
    catalog.container->visit([&](Resource, const ContainerKey* key) {
        const auto* entry = static_cast<const nw::detail::StaticDirectoryKey*>(key);
        for (auto& src : catalog.sources) {
            if (path_to_string(src.path) == entry->path) { src.key = key; }
        }
    });
    kernel::resman().build_registry();
    views.authority.sequence = static_cast<uint64_t>(recovered.commit_sequence());
    ASSERT_TRUE(recover_workspace_operations(recovered, project, views, catalog, error)) << error;
    EXPECT_FALSE(recovered.fenced());
    EXPECT_EQ(recovered.files_sequence(), recovered.commit_sequence());
    EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["workspace_authoring_test.propsets.State"]["value"], 7);
    recovered.close();
}

TEST_F(WorkspaceAuthoringBootstrap, BootstrapOutcomesAreAcknowledgedPastReceiptWindow)
{
    const auto unbootstrapped = source();
    const auto query_bootstrap_stream = [&]() {
        std::array<int64_t, 3> row{-1, -1, -1};
        sqlite3* db = nullptr;
        EXPECT_EQ(sqlite3_open(path_to_string(project / ".rollnw/workspace.sqlite3").c_str(), &db), SQLITE_OK);
        sqlite3_stmt* stmt = nullptr;
        EXPECT_EQ(sqlite3_prepare_v2(db,
                      "SELECT last_sequence, acknowledged, floor FROM streams WHERE principal='server-uuid-bootstrap'",
                      -1, &stmt, nullptr),
            SQLITE_OK);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            row[0] = sqlite3_column_int64(stmt, 0);
            row[1] = sqlite3_column_int64(stmt, 1);
            row[2] = sqlite3_column_int64(stmt, 2);
        }
        sqlite3_finalize(stmt);
        sqlite3_close(db);
        return row;
    };

    const uint32_t area_id = 1;
    for (int64_t seq = 1; seq <= 1025; ++seq) {
        item = kernel::objects().get<Area>(root)->items[0];
        ASSERT_TRUE(item->uuid.is_nil()) << "iteration " << seq;
        selections[0].owner = item->handle();
        auto request = edit("Boot " + std::to_string(seq));
        request.sequence = seq;
        auto admitted = grant();
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&request, 1}, {&result, 1}, error))
            << "iteration " << seq << ": " << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed)
            << "iteration " << seq << ": " << result.outcome.diagnostic;
        ASSERT_FALSE(item->uuid.is_nil());
        const WorkspaceAcknowledgment client_ack{stream.number, seq};
        ASSERT_TRUE(store.acknowledge_outcomes({&client_ack, 1}, error)) << error;
        ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;
        if (seq == 1 || seq == 1024 || seq == 1025) {
            const auto row = query_bootstrap_stream();
            EXPECT_EQ(row[0], seq);
            EXPECT_EQ(row[1], seq);
            EXPECT_EQ(row[2], std::max<int64_t>(1, seq - 1023));
        }
        if (seq < 1025) {
            ASSERT_TRUE(release_catalog_views(views, error)) << error;
            write(project / "shared/areas/one.caf.json", unbootstrapped);
            catalog.resources[0].size = static_cast<uint32_t>(unbootstrapped.size());
            catalog.sources[0].modified = fs::last_write_time(project / "shared/areas/one.caf.json");
            ASSERT_TRUE(load_catalog_areas(views, catalog, {&area_id, 1}, {&root, 1}, error)) << error;
        }
    }
}

namespace {
class WorkspaceContainerAuthoring : public WorkspaceAuthoringTest {
protected:
    bool placement_blueprints() const override { return true; }
    bool seed_inventory() const override { return true; }
    bool seed_store_and_creature() const override { return true; }
    bool standalone_container_blueprints() const override { return true; }
};
} // namespace

TEST_F(WorkspaceContainerAuthoring, ContainerPlacementRemovalUndoRedoCheckpointAndCrashRecovery)
{
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    const ObjectHandle box = item->handle();
    const InventoryPlacementTarget place_grant{box, ObjectHandle{}};

    {
        WorkspaceAuthoring live;
        ASSERT_TRUE(initialize_workspace_authoring(store, project, views, catalog, transport, live, error)) << error;

        // 1. Place placed_leaf into container inventory at (1, 0).
        WorkspaceIntent place_req;
        place_req.store_token = store.token();
        place_req.stream = stream.number;
        place_req.sequence = 1;
        place_req.kind = WorkspaceIntentKind::place_container_items;
        place_req.assignments.propsets = {41, 5};
        place_req.container_placements = {{box, WorkspaceCollection::inventory, 1, 0, inventory_slot_grid, false, "placed_leaf"}};
        auto admitted = grant();
        admitted.placements = {&place_grant, 1};
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&place_req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_EQ(result.created.size(), 1u);
        const ObjectHandle placed = result.created[0];
        ASSERT_TRUE(kernel::objects().valid(placed));
        EXPECT_FALSE(kernel::objects().get<Item>(placed)->uuid.is_nil());
        EXPECT_EQ(item->inventory().items.size(), 2u);
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;
        EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["components"]["inventory"].size(), 2u);

        // 2. Undo placement -> detaches cleanly, retaining same handle.
        const WorkspaceAreaMemberGrant member_grant{box, placed};
        auto comp_grant = grant();
        comp_grant.removals = {&member_grant, 1};
        const auto* hist = live.history()->find({stream.number, 1});
        ASSERT_NE(hist, nullptr);
        WorkspaceIntent comp;
        comp.store_token = store.token();
        comp.stream = stream.number;
        comp.sequence = 2;
        comp.kind = WorkspaceIntentKind::compensate;
        comp.assignments.propsets = {41, 5};
        comp.compensation = {{stream.number, 1}, hist->transition, hist->phase};
        ASSERT_TRUE(accept_workspace_intents(live, {&comp_grant, 1}, {&comp, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_TRUE(kernel::objects().valid(placed));
        EXPECT_EQ(item->inventory().items.size(), 1u);
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;
        EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["components"]["inventory"].size(), 1u);

        // 3. Redo placement -> restores exact same handle at (1, 0).
        hist = live.history()->find({stream.number, 1});
        comp.sequence = 3;
        comp.compensation = {{stream.number, 1}, hist->transition, hist->phase};
        ASSERT_TRUE(accept_workspace_intents(live, {&comp_grant, 1}, {&comp, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(item->inventory().items.size(), 2u);
        EXPECT_EQ(inventory_item_ptr(item->inventory().items[1])->handle(), placed);

        // 4. Remove placed item explicitly via remove_container_items -> undo -> redo.
        WorkspaceIntent rem_req;
        rem_req.store_token = store.token();
        rem_req.stream = stream.number;
        rem_req.sequence = 4;
        rem_req.kind = WorkspaceIntentKind::remove_container_items;
        rem_req.assignments.propsets = {41, 5};
        rem_req.container_removals = {{box, placed, WorkspaceCollection::inventory, 1, 0, inventory_slot_grid}};
        ASSERT_TRUE(accept_workspace_intents(live, {&comp_grant, 1}, {&rem_req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(item->inventory().items.size(), 1u);
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;
        EXPECT_EQ(nlohmann::json::parse(source())["items"][0]["components"]["inventory"].size(), 1u);

        // 5. Undo removal, then place a second item at (2, 0) WITHOUT checkpointing, and simulate crash!
        hist = live.history()->find({stream.number, 4});
        comp.sequence = 5;
        comp.compensation = {{stream.number, 4}, hist->transition, hist->phase};
        ASSERT_TRUE(accept_workspace_intents(live, {&comp_grant, 1}, {&comp, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(item->inventory().items.size(), 2u);

        place_req.sequence = 6;
        place_req.container_placements = {{box, WorkspaceCollection::inventory, 2, 0, inventory_slot_grid, false, "placed_leaf"}};
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&place_req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_GT(store.commit_sequence(), store.files_sequence());
        // Drop `live` without checkpointing to test durable container membership replay.
    }

    for (auto& allocation : views.allocations) {
        allocation.authoring_retained = false;
    }
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    store.close();

    WorkspaceStore recovered;
    ASSERT_TRUE(recovered.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(recovered.fenced());
    views.authority.sequence = static_cast<uint64_t>(recovered.commit_sequence());
    ASSERT_TRUE(recover_workspace_operations(recovered, project, views, catalog, error)) << error;
    EXPECT_FALSE(recovered.fenced());
    const auto final_inv = nlohmann::json::parse(source())["items"][0]["components"]["inventory"];
    ASSERT_EQ(final_inv.size(), 3u);
    EXPECT_EQ(final_inv[1]["position"], nlohmann::json::array({1, 0}));
    EXPECT_EQ(final_inv[2]["position"], nlohmann::json::array({2, 0}));
    recovered.close();
}

TEST_F(WorkspaceContainerAuthoring, StoreAndCreatureEquipmentContainerAuthoringUndoAndCrashRecovery)
{
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    auto* area = kernel::objects().get<Area>(root);
    ASSERT_TRUE(area && area->stores.size() == 1u && area->creatures.size() == 1u);
    const ObjectHandle store_handle = area->stores[0]->handle();
    const ObjectHandle creature_handle = area->creatures[0]->handle();

    const std::array place_grants{InventoryPlacementTarget{store_handle, ObjectHandle{}},
        InventoryPlacementTarget{creature_handle, ObjectHandle{}}};
    std::vector<InventoryPlacementTarget> sorted_grants(place_grants.begin(), place_grants.end());
    std::ranges::sort(sorted_grants);
    auto admitted = grant();
    admitted.placements = sorted_grants;

    {
        WorkspaceAuthoring live;
        ASSERT_TRUE(initialize_workspace_authoring(store, project, views, catalog, transport, live, error)) << error;

        // 1. Place placed_leaf into Store weapons category (auto find_slot) and checkpoint.
        WorkspaceIntent req;
        req.store_token = store.token();
        req.stream = stream.number;
        req.sequence = 1;
        req.kind = WorkspaceIntentKind::place_container_items;
        req.assignments.propsets = {41, 5};
        req.container_placements = {
            {store_handle, WorkspaceCollection::store_weapons, UINT16_MAX, UINT16_MAX, inventory_slot_grid, true, "placed_leaf"},
        };
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_EQ(result.created.size(), 1u);
        const ObjectHandle store_item = result.created[0];
        EXPECT_EQ(area->stores[0]->inventory().weapons.items.size(), 1u);
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;
        const auto store_weapons_json = nlohmann::json::parse(source())["stores"][0]["components"]["store_inventory"]["weapons"];
        ASSERT_EQ(store_weapons_json.size(), 1u);
        EXPECT_EQ(store_weapons_json[0]["infinite"], true);

        // 2. Remove Store item using WorkspaceCollection::root (auto category resolution).
        const WorkspaceAreaMemberGrant store_member{store_handle, store_item};
        auto rem_grant = grant();
        rem_grant.removals = {&store_member, 1};
        WorkspaceIntent rem;
        rem.store_token = store.token();
        rem.stream = stream.number;
        rem.sequence = 2;
        rem.kind = WorkspaceIntentKind::remove_container_items;
        rem.assignments.propsets = {41, 5};
        rem.container_removals = {{store_handle, store_item, WorkspaceCollection::root, 0, 0, inventory_slot_grid}};
        ASSERT_TRUE(accept_workspace_intents(live, {&rem_grant, 1}, {&rem, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_TRUE(area->stores[0]->inventory().weapons.items.empty());

        // 3. Undo Store removal + place placed_leaf into Creature equipment slot 4 WITHOUT checkpointing -> crash recovery!
        const auto* hist = live.history()->find({stream.number, 2});
        ASSERT_NE(hist, nullptr);
        WorkspaceIntent undo;
        undo.store_token = store.token();
        undo.stream = stream.number;
        undo.sequence = 3;
        undo.kind = WorkspaceIntentKind::compensate;
        undo.assignments.propsets = {41, 5};
        undo.compensation = {{stream.number, 2}, hist->transition, hist->phase};
        ASSERT_TRUE(accept_workspace_intents(live, {&rem_grant, 1}, {&undo, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        EXPECT_EQ(area->stores[0]->inventory().weapons.items.size(), 1u);

        req.sequence = 4;
        req.container_placements = {{creature_handle, WorkspaceCollection::equipment, 0, 0, 4, false, "placed_leaf"}};
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_EQ(result.created.size(), 1u);
        EXPECT_EQ(get_equipped_item(area->creatures[0], static_cast<EquipIndex>(4))->handle(), result.created[0]);
        ASSERT_GT(store.commit_sequence(), store.files_sequence());
        // Drop `live` without checkpointing.
    }

    for (auto& allocation : views.allocations) {
        allocation.authoring_retained = false;
    }
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    store.close();

    WorkspaceStore recovered;
    ASSERT_TRUE(recovered.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(recovered.fenced());
    views.authority.sequence = static_cast<uint64_t>(recovered.commit_sequence());
    ASSERT_TRUE(recover_workspace_operations(recovered, project, views, catalog, error)) << error;
    EXPECT_FALSE(recovered.fenced());
    const auto recovered_json = nlohmann::json::parse(source());
    EXPECT_EQ(recovered_json["stores"][0]["components"]["store_inventory"]["weapons"].size(), 1u);
    const std::string slot_name{equip_index_to_string(static_cast<EquipIndex>(4))};
    EXPECT_TRUE(recovered_json["creatures"][0]["components"]["equipment"].contains(slot_name));
    recovered.close();
}

TEST_F(WorkspaceContainerAuthoring, StandaloneBlueprintContainerPlacementRemovalUndoAndCrashRecovery)
{
    ASSERT_TRUE(close_workspace_authoring(owner, error)) << error;
    uint32_t cr_id = 0, st_id = 0;
    for (const auto& res : catalog.resources) {
        if (res.name == "standalone_cr") { cr_id = res.id; }
        if (res.name == "standalone_st") { st_id = res.id; }
    }
    ASSERT_NE(cr_id, 0u);
    ASSERT_NE(st_id, 0u);
    const std::array bp_ids{cr_id, st_id};
    std::array<ObjectHandle, 2> bp_handles{};
    ASSERT_TRUE(load_catalog_objects(views, catalog, bp_ids, bp_handles, error)) << error;
    const ObjectHandle cr_handle = bp_handles[0];
    const ObjectHandle st_handle = bp_handles[1];

    const std::array place_grants{InventoryPlacementTarget{cr_handle, ObjectHandle{}},
        InventoryPlacementTarget{st_handle, ObjectHandle{}}};
    std::vector<InventoryPlacementTarget> sorted_grants(place_grants.begin(), place_grants.end());
    std::ranges::sort(sorted_grants);
    auto admitted = grant();
    admitted.placements = sorted_grants;

    const auto read_json = [&](const char* rel) {
        std::ifstream f{project / "shared" / rel};
        return nlohmann::json::parse(f);
    };

    {
        WorkspaceAuthoring live;
        ASSERT_TRUE(initialize_workspace_authoring(store, project, views, catalog, transport, live, error)) << error;

        // 1. Place placed_leaf into standalone Creature inventory & equipment, and standalone Store weapons.
        WorkspaceIntent req;
        req.store_token = store.token();
        req.stream = stream.number;
        req.sequence = 1;
        req.kind = WorkspaceIntentKind::place_container_items;
        req.assignments.propsets = {41, 5};
        req.container_placements = {{cr_handle, WorkspaceCollection::inventory, 0, 0, inventory_slot_grid, false, "placed_leaf"}};
        WorkspaceAuthoringResult result;
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_EQ(result.created.size(), 1u);
        const ObjectHandle cr_inv_item = result.created[0];
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;

        {
            const auto cr_json = read_json("standalone_cr.utc.json");
            ASSERT_EQ(cr_json["components"]["inventory"].size(), 1u);
            EXPECT_TRUE(cr_json["components"]["inventory"][0]["item"].is_string());
            EXPECT_EQ(cr_json["components"]["inventory"][0]["item"], "placed_leaf");
        }

        // 2. Remove from standalone Creature inventory and verify checkpoint clears it.
        const WorkspaceAreaMemberGrant cr_member{cr_handle, cr_inv_item};
        auto rem_grant = grant();
        rem_grant.removals = {&cr_member, 1};
        WorkspaceIntent rem;
        rem.store_token = store.token();
        rem.stream = stream.number;
        rem.sequence = 2;
        rem.kind = WorkspaceIntentKind::remove_container_items;
        rem.assignments.propsets = {41, 5};
        rem.container_removals = {{cr_handle, cr_inv_item, WorkspaceCollection::inventory, 0, 0, inventory_slot_grid}};
        ASSERT_TRUE(accept_workspace_intents(live, {&rem_grant, 1}, {&rem, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_TRUE(checkpoint_workspace_authoring(live, error)) << error;
        EXPECT_TRUE(read_json("standalone_cr.utc.json")["components"]["inventory"].empty());

        // 3. Undo removal and place into standalone Store weapons WITHOUT checkpointing -> crash recovery!
        const auto* hist = live.history()->find({stream.number, 2});
        ASSERT_NE(hist, nullptr);
        WorkspaceIntent undo;
        undo.store_token = store.token();
        undo.stream = stream.number;
        undo.sequence = 3;
        undo.kind = WorkspaceIntentKind::compensate;
        undo.assignments.propsets = {41, 5};
        undo.compensation = {{stream.number, 2}, hist->transition, hist->phase};
        ASSERT_TRUE(accept_workspace_intents(live, {&rem_grant, 1}, {&undo, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;

        req.sequence = 4;
        req.container_placements = {{st_handle, WorkspaceCollection::store_weapons, UINT16_MAX, UINT16_MAX, inventory_slot_grid, true, "placed_leaf"}};
        ASSERT_TRUE(accept_workspace_intents(live, {&admitted, 1}, {&req, 1}, {&result, 1}, error)) << error;
        ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
        ASSERT_GT(store.commit_sequence(), store.files_sequence());
        // Drop `live` without checkpointing.
    }

    for (auto& allocation : views.allocations) {
        allocation.authoring_retained = false;
    }
    ASSERT_TRUE(release_catalog_views(views, error)) << error;
    store.close();

    WorkspaceStore recovered;
    ASSERT_TRUE(recovered.open_for_recovery(project, error)) << error;
    ASSERT_TRUE(recovered.fenced());
    views.authority.sequence = static_cast<uint64_t>(recovered.commit_sequence());
    ASSERT_TRUE(recover_workspace_operations(recovered, project, views, catalog, error)) << error;
    EXPECT_FALSE(recovered.fenced());

    const auto cr_final = read_json("standalone_cr.utc.json");
    ASSERT_EQ(cr_final["components"]["inventory"].size(), 1u);
    EXPECT_EQ(cr_final["components"]["inventory"][0]["item"], "placed_leaf");
    const auto st_final = read_json("standalone_st.utm.json");
    ASSERT_EQ(st_final["components"]["store_inventory"]["weapons"].size(), 1u);
    EXPECT_EQ(st_final["components"]["store_inventory"]["weapons"][0]["item"], "placed_leaf");
    EXPECT_EQ(st_final["components"]["store_inventory"]["weapons"][0]["infinite"], true);
    recovered.close();
}

TEST_F(WorkspaceContainerAuthoring, EquipmentPolicyFailureDuringContainerPlacementFencesWorkspace)
{
    auto* area = kernel::objects().get<Area>(root);
    ASSERT_TRUE(area && area->creatures.size() == 1u);
    const ObjectHandle creature_handle = area->creatures[0]->handle();

    ASSERT_TRUE(kernel::runtime()
            .execute_script("workspace_authoring_test.profile", "set_fail_equipment_publication",
                {smalls::Value::make_bool(true)})
            .ok());

    const InventoryPlacementTarget place_grant{creature_handle, ObjectHandle{}};
    auto admitted = grant();
    admitted.placements = {&place_grant, 1};

    WorkspaceIntent req;
    req.store_token = store.token();
    req.stream = stream.number;
    req.sequence = 1;
    req.kind = WorkspaceIntentKind::place_container_items;
    req.assignments.propsets = {41, 5};
    req.container_placements = {{creature_handle, WorkspaceCollection::equipment, 0, 0, 4, false, "placed_leaf"}};
    WorkspaceAuthoringResult result;
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&req, 1}, {&result, 1}, error));
    EXPECT_NE(error.find("Equipment policy publication script failed"), std::string::npos) << error;
    EXPECT_TRUE(owner.fenced());
    EXPECT_FALSE(owner.ready());

    // Once fenced, subsequent authoring calls must reject until recovery.
    req.sequence = 2;
    req.container_placements = {{creature_handle, WorkspaceCollection::inventory, 0, 0, inventory_slot_grid, false, "placed_leaf"}};
    error.clear();
    EXPECT_FALSE(accept_workspace_intents(owner, {&admitted, 1}, {&req, 1}, {&result, 1}, error));
    EXPECT_NE(error.find("requires recovery"), std::string::npos) << error;
}

TEST_F(WorkspaceContainerAuthoring, EquipmentPolicyFailureDuringPlacementAssignmentFencesWorkspace)
{
    auto* area = kernel::objects().get<Area>(root);
    ASSERT_TRUE(area && area->creatures.size() == 1u);
    const ObjectHandle creature_handle = area->creatures[0]->handle();

    const InventoryPlacementTarget place_grant{creature_handle, ObjectHandle{}};
    auto admitted = grant();
    admitted.placements = {&place_grant, 1};

    WorkspaceIntent place_req;
    place_req.store_token = store.token();
    place_req.stream = stream.number;
    place_req.sequence = 1;
    place_req.kind = WorkspaceIntentKind::place_container_items;
    place_req.assignments.propsets = {41, 5};
    place_req.container_placements = {{creature_handle, WorkspaceCollection::inventory, 0, 0, inventory_slot_grid, false, "placed_leaf"}};
    WorkspaceAuthoringResult result;
    ASSERT_TRUE(accept_workspace_intents(owner, {&admitted, 1}, {&place_req, 1}, {&result, 1}, error)) << error;
    ASSERT_EQ(result.outcome.status, WorkspaceOutcomeStatus::committed) << result.outcome.diagnostic;
    ASSERT_EQ(result.created.size(), 1u);
    const ObjectHandle placed_item = result.created[0];
    ASSERT_TRUE(checkpoint_workspace_authoring(owner, error)) << error;

    ASSERT_TRUE(kernel::runtime()
            .execute_script("workspace_authoring_test.profile", "set_fail_equipment_publication",
                {smalls::Value::make_bool(true)})
            .ok());

    const InventoryPlacementTarget equip_target{creature_handle, placed_item};
    auto equip_grant = grant();
    equip_grant.placements = {&equip_target, 1};

    WorkspaceIntent assign_req;
    assign_req.store_token = store.token();
    assign_req.stream = stream.number;
    assign_req.sequence = 2;
    ASSERT_TRUE(capture_workspace_assignments(owner, equip_grant, {}, {}, assign_req.assignments, error, {}, {}, {}, {&equip_target, 1})) << error;
    ASSERT_EQ(assign_req.assignments.placements.size(), 1u);
    assign_req.assignments.placements[0].desired = {0, 0, 4};

    EXPECT_FALSE(accept_workspace_intents(owner, {&equip_grant, 1}, {&assign_req, 1}, {&result, 1}, error));
    EXPECT_NE(error.find("Equipment policy publication script failed"), std::string::npos) << error;
    EXPECT_TRUE(owner.fenced());
    EXPECT_FALSE(owner.ready());

    assign_req.sequence = 3;
    error.clear();
    EXPECT_FALSE(accept_workspace_intents(owner, {&equip_grant, 1}, {&assign_req, 1}, {&result, 1}, error));
    EXPECT_NE(error.find("requires recovery"), std::string::npos) << error;
}

namespace {
class WorkspaceContainerPeer : public WorkspaceAuthoringPeer {
protected:
    bool placement_blueprints() const override { return true; }
    bool seed_inventory() const override { return true; }
};
} // namespace

TEST_F(WorkspaceContainerPeer, TwoPeerWireContainerPlacementRemovalAndRevocation)
{
    connect(0);
    connect(1);
    const auto first = open_stream(0);
    const auto second = open_stream(1);
    const auto first_peer = peer(first.stream);
    const auto second_peer = peer(second.stream);
    const ObjectHandle box = item->handle();

    const InventoryPlacementTarget place_grant{box, ObjectHandle{}};
    WorkspaceAuthoringGrant granted{first.stream, 41, 5};
    granted.placements = {&place_grant, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;
    const WorkspaceAuthoringGrant empty{second.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&second_peer, 1}, {&empty, 1}, error)) << error;

    // Peer 1 without placement grant is rejected.
    WorkspaceIntent req;
    req.store_token = store.token();
    req.stream = second.stream;
    req.sequence = 1;
    req.kind = WorkspaceIntentKind::place_container_items;
    req.assignments.propsets = {41, 5};
    req.container_placements = {{box, WorkspaceCollection::inventory, 1, 0, inventory_slot_grid, false, "placed_leaf"}};
    EXPECT_EQ(outcome(1, req).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(item->inventory().items.size(), 1u);

    // Peer 0 commits container placement over wire.
    req.stream = first.stream;
    const auto placed_reply = outcome(0, req);
    ASSERT_EQ(placed_reply.outcome.status, WorkspaceOutcomeStatus::committed) << placed_reply.outcome.diagnostic;
    ASSERT_EQ(item->inventory().items.size(), 2u);
    const ObjectHandle placed = inventory_item_ptr(item->inventory().items[1])->handle();

    // Grant removal to Peer 0; Peer 1 still rejected on forged removal.
    const WorkspaceAreaMemberGrant member_grant{box, placed};
    granted.removals = {&member_grant, 1};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&granted, 1}, error)) << error;

    WorkspaceIntent rem;
    rem.store_token = store.token();
    rem.stream = second.stream;
    rem.sequence = 2;
    rem.kind = WorkspaceIntentKind::remove_container_items;
    rem.assignments.propsets = {41, 5};
    rem.container_removals = {{box, placed, WorkspaceCollection::inventory, 1, 0, inventory_slot_grid}};
    EXPECT_EQ(outcome(1, rem).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(item->inventory().items.size(), 2u);

    rem.stream = first.stream;
    rem.sequence = 2;
    const auto removed_reply = outcome(0, rem);
    ASSERT_EQ(removed_reply.outcome.status, WorkspaceOutcomeStatus::committed) << removed_reply.outcome.diagnostic;
    EXPECT_EQ(item->inventory().items.size(), 1u);
    EXPECT_TRUE(kernel::objects().valid(placed));

    // Undo removal over wire -> restores exact same handle.
    const auto* entry = owner.history()->find({first.stream, 2});
    ASSERT_NE(entry, nullptr);
    WorkspaceIntent comp;
    comp.store_token = store.token();
    comp.stream = first.stream;
    comp.sequence = 3;
    comp.kind = WorkspaceIntentKind::compensate;
    comp.assignments.propsets = {41, 5};
    comp.compensation = {{first.stream, 2}, entry->transition, entry->phase};
    const auto undone = outcome(0, comp);
    ASSERT_EQ(undone.outcome.status, WorkspaceOutcomeStatus::committed) << undone.outcome.diagnostic;
    ASSERT_EQ(item->inventory().items.size(), 2u);
    EXPECT_EQ(inventory_item_ptr(item->inventory().items[1])->handle(), placed);

    // Revoking Peer 0's grants blocks subsequent redo.
    const WorkspaceAuthoringGrant revoked{first.stream, 41, 5};
    ASSERT_TRUE(grant_transport_authoring(transport, {&first_peer, 1}, {&revoked, 1}, error)) << error;
    entry = owner.history()->find({first.stream, 2});
    comp.sequence = 4;
    comp.compensation = {{first.stream, 2}, entry->transition, entry->phase};
    EXPECT_EQ(outcome(0, comp).outcome.status, WorkspaceOutcomeStatus::rejected);
    EXPECT_EQ(item->inventory().items.size(), 2u);
}

namespace {
class WorkspaceLifecyclePeer : public WorkspaceAuthoringPeer {
protected:
    bool placement_blueprints() const override { return true; }
    bool seed_store_and_creature() const override { return true; }
    bool standalone_container_blueprints() const override { return true; }
    bool full_tileset_topology() const override { return true; }
    void SetUp() override
    {
        WorkspaceAuthoringPeer::SetUp();
        ASSERT_FALSE(HasFatalFailure());
        transport.toolset_text_authoring = true;
    }

    uint32_t module_id = 0;
    void register_module(std::string_view entry = "one")
    {
        auto* module = kernel::objects().make<Module>();
        ASSERT_NE(module, nullptr);
        module->areas = Vector<Resref>{Resref{"one"}};
        module->entry_area = Resref{entry};
        nlohmann::json doc;
        ASSERT_TRUE(Module::serialize(module, doc));
        doc["extension"] = "preserve";
        const auto path = project / "module.ifo.json";
        write(path, doc.dump());
        module_id = static_cast<uint32_t>(catalog.resources.size() + 1);
        catalog.resources.push_back({module_id, static_cast<uint32_t>(fs::file_size(path)), ResourceType::ifo, "module.ifo.json", "Module", "json", true});
        catalog.sources.push_back({path, fs::last_write_time(path)});
        ASSERT_TRUE(register_view_module(views.authority, module->handle(), error)) << error;
        ASSERT_TRUE(register_catalog_module(views, catalog, module_id, error)) << error;
    }

    void expect_membership(const Vector<Resref>& expected)
    {
        const auto* module = kernel::objects().get<Module>(views.authority.module.object);
        ASSERT_NE(module, nullptr);
        EXPECT_EQ(module->areas.as<Vector<Resref>>(), expected);
        std::string bytes;
        ASSERT_TRUE(read_catalog_resources(catalog, {&module_id, 1}, {&bytes, 1}, error)) << error;
        const auto doc = nlohmann::json::parse(bytes);
        EXPECT_EQ(doc.at("areas").get<Vector<Resref>>(), expected);
        EXPECT_EQ(doc.at("extension"), "preserve");
        const auto slot = std::ranges::find(views.authority.roots, module_id, [](const auto& row) { return row.source.document; });
        ASSERT_NE(slot, views.authority.roots.end());
        const auto index = slot - views.authority.roots.begin();
        EXPECT_EQ(views.area_source_digests[index], server::detail::workspace_digest(bytes));
        EXPECT_GE(views.allocations[index].bytes, bytes.size());
    }

    WorkspaceLifecycleReply lifecycle(size_t client, const WorkspaceLifecycleRequest& request,
        std::vector<BrowserMessage>& patches)
    {
        std::string encoded;
        EXPECT_TRUE(encode_workspace_lifecycle_requests({&request, 1}, {&encoded, 1}));
        send_wire(client, encoded);
        for (int step = 0; step < 32; ++step) {
            const auto bytes = receive_wire(client);
            const std::string_view wire{bytes};
            WorkspaceLifecycleReply reply;
            if (decode_workspace_lifecycle_replies({&wire, 1}, {&reply, 1})) {
                return reply;
            }
            BrowserMessage msg;
            if (decode_browser_messages({&wire, 1}, {&msg, 1})) {
                patches.push_back(std::move(msg));
                continue;
            }
            ADD_FAILURE() << "Unexpected wire message: " << bytes;
            break;
        }
        return {};
    }

    void ack_revision_both(std::vector<BrowserMessage>& p0_patches, uint64_t expected_rev,
        BrowserMessage& p0_out, BrowserMessage& p1_out)
    {
        if (!p0_patches.empty()) {
            p0_out = std::move(p0_patches.back());
            p0_patches.pop_back();
        } else {
            p0_out = receive(0);
        }
        p1_out = receive(1);
        EXPECT_EQ(p0_out.kind, BrowserMessageKind::resource_patch);
        EXPECT_EQ(p1_out.kind, BrowserMessageKind::resource_patch);
        EXPECT_EQ(p0_out.content_revision, expected_rev);
        EXPECT_EQ(p1_out.content_revision, expected_rev);
        ack(0, expected_rev);
        ack(1, expected_rev);
        await_barrier();
    }
};
} // namespace

TEST_F(WorkspaceLifecyclePeer, AreaCreateAndDeleteBroadcastCatalogTopologyAndEnforceTombstones)
{
    register_module();
    ASSERT_FALSE(HasFatalFailure());
    const auto draft = project / "shared/areas/draft.caf.json";
    write(draft, source());
    const auto draft_id = static_cast<uint32_t>(catalog.resources.size() + 1);
    catalog.resources.push_back({draft_id, static_cast<uint32_t>(fs::file_size(draft)), ResourceType::caf, "shared/areas/draft.caf.json", "Draft", "json", false});
    catalog.sources.push_back({draft, fs::last_write_time(draft)});
    connect(0);
    connect(1);
    (void)open_stream(0);
    (void)open_stream(1);

    const size_t initial_count = catalog.resources.size();
    const uint64_t rev0 = catalog.content_revision;

    // 1. Create a new 2x2 area over wire.
    WorkspaceLifecycleRequest create_req{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = rev0,
        .kind = WorkspaceLifecycleKind::create_areas,
        .areas = {{"shared/areas", "arena_new", "Arena New", "authoring_tiles", 2, 2}},
    };
    std::vector<BrowserMessage> p0_patches;
    const auto created = lifecycle(0, create_req, p0_patches);
    ASSERT_TRUE(created.ok) << created.diagnostic;
    ASSERT_EQ(created.paths.size(), 1u);
    EXPECT_EQ(created.paths[0], "shared/areas/arena_new.caf.json");
    EXPECT_EQ(created.content_revision, rev0 + 1);
    EXPECT_TRUE(fs::is_regular_file(project / "shared/areas/arena_new.caf.json"));
    EXPECT_TRUE(kernel::resman().contains(Resource{Resref{"arena_new"}, ResourceType::caf}));
    ASSERT_EQ(catalog.resources.size(), initial_count + 2u);

    BrowserMessage p0_patch, p1_patch;
    ack_revision_both(p0_patches, rev0 + 1, p0_patch, p1_patch);
    ASSERT_EQ(p0_patch.patches.size(), 1u);
    EXPECT_EQ(p0_patch.patches.front().id, module_id);
    EXPECT_TRUE(p0_patch.patches.front().content_changed);
    EXPECT_EQ(p1_patch.patches, p0_patch.patches);
    expect_membership({Resref{"one"}, Resref{"arena_new"}});
    ASSERT_EQ(p0_patch.added.size(), 2u);
    ASSERT_EQ(p1_patch.added.size(), 2u);
    EXPECT_EQ(p0_patch.added[0].id, p1_patch.added[0].id);
    EXPECT_EQ(p0_patch.added[0].path, "shared/areas/arena_new.caf.json");
    EXPECT_EQ(p0_patch.added[0].format, "json");
    EXPECT_EQ(p0_patch.added[1].format, "tiles");
    const uint32_t area_id = p0_patch.added[0].id;
    const uint32_t tiles_id = p0_patch.added[1].id;

    // 2. Duplicate ResRef rejects cleanly without mutating revision or catalog.
    create_req.request = 2;
    create_req.content_revision = catalog.content_revision;
    const auto dup = lifecycle(0, create_req, p0_patches);
    EXPECT_FALSE(dup.ok);
    EXPECT_EQ(catalog.content_revision, rev0 + 1);
    EXPECT_EQ(catalog.resources.size(), initial_count + 2u);

    // 3. Delete the created area over wire.
    WorkspaceLifecycleRequest delete_req{
        .request = 3,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::delete_areas,
        .deletions = {{area_id, "shared/areas/arena_new.caf.json"}},
    };
    const auto deleted = lifecycle(0, delete_req, p0_patches);
    ASSERT_TRUE(deleted.ok) << deleted.diagnostic;
    EXPECT_EQ(deleted.content_revision, rev0 + 2);
    EXPECT_FALSE(fs::exists(project / "shared/areas/arena_new.caf.json"));
    EXPECT_FALSE(kernel::resman().contains(Resource{Resref{"arena_new"}, ResourceType::caf}));
    EXPECT_EQ(catalog.resources[area_id - 1].format, "deleted");
    EXPECT_EQ(catalog.resources[area_id - 1].size, 0u);
    EXPECT_EQ(catalog.resources[tiles_id - 1].format, "deleted");
    EXPECT_EQ(catalog.resources[tiles_id - 1].size, 0u);

    ack_revision_both(p0_patches, rev0 + 2, p0_patch, p1_patch);
    ASSERT_EQ(p0_patch.patches.size(), 1u);
    EXPECT_EQ(p0_patch.patches.front().id, module_id);
    EXPECT_EQ(p1_patch.patches, p0_patch.patches);
    expect_membership({Resref{"one"}});
    EXPECT_TRUE(fs::is_regular_file(draft));
    EXPECT_EQ(p0_patch.removed, (std::vector<uint32_t>{area_id, tiles_id}));
    EXPECT_EQ(p1_patch.removed, p0_patch.removed);

    // Tombstoned catalog resource reads must reject.
    std::string read_out;
    EXPECT_FALSE(read_catalog_resources(catalog, {&area_id, 1}, {&read_out, 1}, error));

    // Deleting an unlisted draft must leave the IFO untouched.
    delete_req.request = 4;
    delete_req.content_revision = catalog.content_revision;
    delete_req.deletions = {{draft_id, "shared/areas/draft.caf.json"}};
    const auto removed_draft = lifecycle(0, delete_req, p0_patches);
    ASSERT_TRUE(removed_draft.ok) << removed_draft.diagnostic;
    ack_revision_both(p0_patches, rev0 + 3, p0_patch, p1_patch);
    EXPECT_TRUE(p0_patch.patches.empty());
    EXPECT_FALSE(fs::exists(draft));
    expect_membership({Resref{"one"}});
}

TEST_F(WorkspaceLifecyclePeer, RejectsEntryAndLastAreaRemovalBeforeChangingFiles)
{
    register_module();
    ASSERT_FALSE(HasFatalFailure());
    connect(0);
    (void)open_stream(0);
    const auto revision = catalog.content_revision;
    WorkspaceLifecycleRequest request{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = revision,
        .kind = WorkspaceLifecycleKind::delete_areas,
        .deletions = {{1, "areas/one.caf.json"}},
    };
    std::vector<BrowserMessage> patches;
    auto rejected = lifecycle(0, request, patches);
    EXPECT_FALSE(rejected.ok);
    EXPECT_NE(rejected.diagnostic.find("last playable area"), std::string::npos) << rejected.diagnostic;
    EXPECT_EQ(catalog.content_revision, revision);
    EXPECT_TRUE(fs::is_regular_file(project / "shared/areas/one.caf.json"));
    expect_membership({Resref{"one"}});

    WorkspaceLifecycleRequest create{
        .request = 2,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = revision,
        .kind = WorkspaceLifecycleKind::create_areas,
        .areas = {{"shared/areas", "second", "Second", "authoring_tiles", 2, 2},
            {"shared/areas", "third", "Third", "authoring_tiles", 2, 2}},
    };
    const auto created = lifecycle(0, create, patches);
    ASSERT_TRUE(created.ok) << created.diagnostic;
    if (patches.empty()) { patches.push_back(receive(0)); }
    ASSERT_EQ(patches.front().added.size(), 4u);
    ack(0, created.content_revision);
    await_barrier();
    request.request = 3;
    request.content_revision = created.content_revision;
    request.deletions.push_back({patches.front().added[0].id, patches.front().added[0].path});
    rejected = lifecycle(0, request, patches);
    EXPECT_FALSE(rejected.ok);
    EXPECT_NE(rejected.diagnostic.find("entry area"), std::string::npos) << rejected.diagnostic;
    EXPECT_EQ(catalog.content_revision, created.content_revision);
    EXPECT_TRUE(fs::is_regular_file(project / "shared/areas/one.caf.json"));
    EXPECT_TRUE(fs::is_regular_file(project / "shared/areas/second.caf.json"));
    expect_membership({Resref{"one"}, Resref{"second"}, Resref{"third"}});
}

TEST_F(WorkspaceLifecyclePeer, RejectsExternalModuleChangesEvenWhenSizeAndTimestampMatch)
{
    register_module();
    ASSERT_FALSE(HasFatalFailure());
    const auto path = project / "module.ifo.json";
    auto external = server::detail::read_workspace_file(path, workspace_document_limit);
    external.replace(external.find("preserve"), 8, "external");
    write(path, external);
    fs::last_write_time(path, catalog.sources[module_id - 1].modified);
    const WorkspaceLifecycleRequest request{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::create_areas,
        .areas = {{"shared/areas", "second", "Second", "authoring_tiles", 2, 2}},
    };
    WorkspaceLifecycleReply reply;
    ASSERT_TRUE(execute_workspace_lifecycles(owner, {&request, 1}, {&reply, 1}, error)) << error;
    EXPECT_FALSE(reply.ok);
    EXPECT_NE(reply.diagnostic.find("changed on disk"), std::string::npos) << reply.diagnostic;
    EXPECT_FALSE(fs::exists(project / "shared/areas/second.caf.json"));
    EXPECT_EQ(server::detail::read_workspace_file(path, workspace_document_limit), external);
    EXPECT_EQ(catalog.content_revision, request.content_revision);
}

TEST_F(WorkspaceLifecyclePeer, ProtectsImplicitEntryAndRestoresFailedDeletion)
{
    register_module("");
    ASSERT_FALSE(HasFatalFailure());
    WorkspaceLifecycleRequest request{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::create_areas,
        .areas = {{"shared/areas", "second", "Second", "authoring_tiles", 2, 2}},
    };
    WorkspaceLifecycleReply reply;
    const auto second = static_cast<uint32_t>(catalog.resources.size() + 1);
    ASSERT_TRUE(execute_workspace_lifecycles(owner, {&request, 1}, {&reply, 1}, error)) << error;
    ASSERT_TRUE(reply.ok) << reply.diagnostic;

    request.request = 2;
    request.content_revision = reply.content_revision;
    request.kind = WorkspaceLifecycleKind::delete_areas;
    request.areas.clear();
    request.deletions = {{1, "areas/one.caf.json"}};
    ASSERT_TRUE(execute_workspace_lifecycles(owner, {&request, 1}, {&reply, 1}, error)) << error;
    EXPECT_FALSE(reply.ok);
    EXPECT_NE(reply.diagnostic.find("entry area"), std::string::npos) << reply.diagnostic;
    EXPECT_TRUE(fs::is_regular_file(project / "shared/areas/one.caf.json"));

    std::string before, after;
    ASSERT_TRUE(read_catalog_resources(catalog, {&second, 1}, {&before, 1}, error)) << error;
    request.request = 3;
    catalog.content_revision = UINT64_MAX;
    request.content_revision = catalog.content_revision;
    request.deletions = {{second, catalog.resources[second - 1].path}};
    ASSERT_TRUE(execute_workspace_lifecycles(owner, {&request, 1}, {&reply, 1}, error)) << error;
    EXPECT_FALSE(reply.ok);
    EXPECT_NE(reply.diagnostic.find("topology publication"), std::string::npos) << reply.diagnostic;
    EXPECT_TRUE(kernel::resman().contains(Resource{Resref{"second"}, ResourceType::caf}));
    ASSERT_TRUE(read_catalog_resources(catalog, {&second, 1}, {&after, 1}, error)) << error;
    EXPECT_EQ(before, after);
    expect_membership({Resref{"one"}, Resref{"second"}});
}

TEST_F(WorkspaceLifecyclePeer, FailedTopologyPublicationRestoresMembershipAndCatalogSource)
{
    register_module();
    ASSERT_FALSE(HasFatalFailure());
    // No next revision can be published. Roll back both the CAF and IFO.
    const auto allocations = views.allocations;
    catalog.content_revision = UINT64_MAX;
    const auto before = server::detail::read_workspace_file(project / "module.ifo.json", workspace_document_limit);
    WorkspaceLifecycleRequest request{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::create_areas,
        .areas = {{"shared/areas", "rolled_back", "Test", "authoring_tiles", 2, 2}},
    };
    WorkspaceLifecycleReply reply;
    ASSERT_TRUE(execute_workspace_lifecycles(owner, {&request, 1}, {&reply, 1}, error)) << error;
    EXPECT_FALSE(reply.ok);
    EXPECT_NE(reply.diagnostic.find("topology publication"), std::string::npos) << reply.diagnostic;
    EXPECT_EQ(views.allocations, allocations);
    EXPECT_FALSE(fs::exists(project / "shared/areas/rolled_back.caf.json"));
    EXPECT_FALSE(kernel::resman().contains(Resource{Resref{"rolled_back"}, ResourceType::caf}));
    EXPECT_EQ(server::detail::read_workspace_file(project / "module.ifo.json", workspace_document_limit), before);
    expect_membership({Resref{"one"}});
}

TEST_F(WorkspaceLifecyclePeer, BlueprintCreateSaveAsUpdateAndValidationBroadcastToPeers)
{
    connect(0);
    connect(1);
    (void)open_stream(0);
    (void)open_stream(1);

    std::vector<BrowserMessage> p0_patches;
    BrowserMessage p0_patch, p1_patch;

    // 1. Create an Item blueprint over wire.
    WorkspaceLifecycleRequest create_bp{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::create_blueprints,
        .blueprints = {{static_cast<uint32_t>(ResourceType::uti), "shared/blueprints/items", "srv_blade", "Server Blade", "", -1, -1, 0}},
    };
    const auto created = lifecycle(0, create_bp, p0_patches);
    ASSERT_TRUE(created.ok) << created.diagnostic;
    ASSERT_EQ(created.paths.size(), 1u);
    EXPECT_EQ(created.paths[0], "shared/blueprints/items/srv_blade.uti.json");
    EXPECT_TRUE(fs::is_regular_file(project / "shared/blueprints/items/srv_blade.uti.json"));
    EXPECT_TRUE(kernel::resman().contains(Resource{Resref{"srv_blade"}, ResourceType::uti}));
    ack_revision_both(p0_patches, created.content_revision, p0_patch, p1_patch);
    ASSERT_EQ(p0_patch.added.size(), 1u);
    EXPECT_EQ(p0_patch.added[0].path, "shared/blueprints/items/srv_blade.uti.json");

    // 2. Save-As from a live Area item object -> strips UUID and publishes new blueprint.
    WorkspaceLifecycleRequest save_as{
        .request = 2,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::save_as_blueprints,
        .save_as = {{item->handle(), "shared/blueprints/items", "copied_item"}},
    };
    const auto saved = lifecycle(0, save_as, p0_patches);
    ASSERT_TRUE(saved.ok) << saved.diagnostic;
    ASSERT_EQ(saved.paths.size(), 1u);
    EXPECT_TRUE(fs::is_regular_file(project / "shared/blueprints/items/copied_item.uti.json"));
    {
        std::ifstream f{project / "shared/blueprints/items/copied_item.uti.json"};
        const auto j = nlohmann::json::parse(f);
        EXPECT_FALSE(j["object"].contains("uuid"));
        EXPECT_EQ(j["object"]["resref"], "copied_item");
    }
    ack_revision_both(p0_patches, saved.content_revision, p0_patch, p1_patch);

    // 3. Update an existing blueprint in place from a live object whose resref matches it.
    item->resref = Resref{"copied_item"};
    item->name.add(LanguageID::english, "Renamed On Server");
    WorkspaceLifecycleRequest update_bp{
        .request = 3,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::update_blueprints,
        .updates = {{item->handle()}},
    };
    const auto updated = lifecycle(0, update_bp, p0_patches);
    ASSERT_TRUE(updated.ok) << updated.diagnostic;
    ack_revision_both(p0_patches, updated.content_revision, p0_patch, p1_patch);
    ASSERT_EQ(p0_patch.patches.size(), 1u);
    {
        std::ifstream f{project / "shared/blueprints/items/copied_item.uti.json"};
        const std::string bytes{std::istreambuf_iterator<char>{f}, {}};
        EXPECT_NE(bytes.find("Renamed On Server"), std::string::npos);
    }

    // 4. Stale/invalid source handle rejects cleanly.
    WorkspaceLifecycleRequest bad_update{
        .request = 4,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::update_blueprints,
        .updates = {{ObjectHandle{ObjectID{99999}, ObjectType::item, 1}}},
    };
    EXPECT_FALSE(lifecycle(0, bad_update, p0_patches).ok);
}

TEST_F(WorkspaceLifecyclePeer, BlueprintReferencesScanCancelApplyAndConflictPreservingRestore)
{
    connect(0);
    connect(1);
    (void)open_stream(0);
    (void)open_stream(1);

    std::vector<BrowserMessage> p0_patches;
    BrowserMessage p0_patch, p1_patch;

    // Create a creature blueprint matching the fixture Area creature resref ("fixture_cr")
    // with CrState.level == 42 so scanning one.caf.json detects a real instance change.
    WorkspaceLifecycleRequest create_bp{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::create_blueprints,
        .blueprints = {{static_cast<uint32_t>(ResourceType::utc), "shared", "fixture_cr", "Updated Creature", "", 0, 0, -1}},
    };
    const auto created = lifecycle(0, create_bp, p0_patches);
    ASSERT_TRUE(created.ok) << created.diagnostic;
    ack_revision_both(p0_patches, created.content_revision, p0_patch, p1_patch);

    const std::string original_area = source();
    ASSERT_NE(original_area.find("52345678-1234-4234-8234-123456789abc"), std::string::npos);
    ASSERT_EQ(original_area.find("\"level\": 42"), std::string::npos);

    // 1. Scan whole module -> finds 1 instance in areas/one.caf.json, then cancel.
    WorkspaceLifecycleRequest scan_req{
        .request = 2,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::scan_blueprint_references,
        .reference_scan = {"fixture_cr", static_cast<uint32_t>(ResourceType::utc), true, 0},
    };
    const auto scan1 = lifecycle(0, scan_req, p0_patches);
    ASSERT_TRUE(scan1.ok) << scan1.diagnostic;
    EXPECT_EQ(scan1.stage, "ready");
    EXPECT_EQ(scan1.instances, 1u);
    ASSERT_FALSE(scan1.operation_id.empty());
    ASSERT_EQ(scan1.paths.size(), 1u);
    EXPECT_EQ(scan1.paths[0], "areas/one.caf.json");

    WorkspaceLifecycleRequest cancel_req{
        .request = 3,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::cancel_blueprint_references,
        .operation_id = scan1.operation_id,
    };
    const auto cancelled = lifecycle(0, cancel_req, p0_patches);
    ASSERT_TRUE(cancelled.ok) << cancelled.diagnostic;
    EXPECT_EQ(cancelled.stage, "cancelled");
    EXPECT_FALSE(fs::exists(project / ".rollnw/operations/blueprints" / scan1.operation_id));

    // 2. Scan again -> Apply -> verify updated area keeps UUID + broadcasts patch.
    scan_req.request = 4;
    const auto scan2 = lifecycle(0, scan_req, p0_patches);
    ASSERT_TRUE(scan2.ok) << scan2.diagnostic;
    WorkspaceLifecycleRequest apply_req{
        .request = 5,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::apply_blueprint_references,
        .operation_id = scan2.operation_id,
    };
    const auto applied = lifecycle(0, apply_req, p0_patches);
    ASSERT_TRUE(applied.ok) << applied.diagnostic;
    EXPECT_EQ(applied.stage, "complete");
    ack_revision_both(p0_patches, applied.content_revision, p0_patch, p1_patch);
    const std::string after_apply = source();
    EXPECT_NE(after_apply.find("\"level\": 42"), std::string::npos);
    EXPECT_NE(after_apply.find("52345678-1234-4234-8234-123456789abc"), std::string::npos);

    // 3. Restore (empty operation_id selects latest) -> restores original bytes.
    WorkspaceLifecycleRequest restore_req{
        .request = 6,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::restore_blueprint_references,
        .operation_id = "",
    };
    const auto restored = lifecycle(0, restore_req, p0_patches);
    ASSERT_TRUE(restored.ok) << restored.diagnostic;
    EXPECT_EQ(restored.stage, "restored");
    ack_revision_both(p0_patches, restored.content_revision, p0_patch, p1_patch);
    EXPECT_EQ(source(), original_area);

    // 4. Scan + Apply again, then simulate subsequent edit -> Restore MUST report conflict!
    scan_req.request = 7;
    scan_req.content_revision = catalog.content_revision;
    const auto scan3 = lifecycle(0, scan_req, p0_patches);
    ASSERT_TRUE(scan3.ok) << scan3.diagnostic;
    apply_req.request = 8;
    apply_req.content_revision = catalog.content_revision;
    apply_req.operation_id = scan3.operation_id;
    const auto applied3 = lifecycle(0, apply_req, p0_patches);
    ASSERT_TRUE(applied3.ok) << applied3.diagnostic;
    ack_revision_both(p0_patches, applied3.content_revision, p0_patch, p1_patch);

    const std::string edited_after = source() + " ";
    write(project / "shared/areas/one.caf.json", edited_after);
    restore_req.request = 9;
    restore_req.content_revision = catalog.content_revision;
    restore_req.operation_id = scan3.operation_id;
    const auto conflict = lifecycle(0, restore_req, p0_patches);
    EXPECT_FALSE(conflict.ok);
    EXPECT_NE(conflict.diagnostic.find("Recovery conflict"), std::string::npos) << conflict.diagnostic;
    EXPECT_EQ(source(), edited_after);
}

TEST_F(WorkspaceLifecyclePeer, PreviewTestActorUpdatesManifestAndRejectsInvalidPaths)
{
    connect(0);
    (void)open_stream(0);

    std::vector<BrowserMessage> patches;
    WorkspaceLifecycleRequest req{
        .request = 1,
        .world = catalog.world,
        .catalog_generation = catalog.generation,
        .content_revision = catalog.content_revision,
        .kind = WorkspaceLifecycleKind::get_preview_test_actor,
    };
    const auto initial = lifecycle(0, req, patches);
    ASSERT_TRUE(initial.ok) << initial.diagnostic;
    EXPECT_TRUE(initial.actor_path.empty());
    ++req.request;
    req.kind = WorkspaceLifecycleKind::set_preview_test_actor;
    req.actor_path = "standalone_cr.utc.json";
    const auto ok_reply = lifecycle(0, req, patches);
    ASSERT_TRUE(ok_reply.ok) << ok_reply.diagnostic;
    EXPECT_EQ(ok_reply.actor_path, "standalone_cr.utc.json");
    ++req.request;
    req.kind = WorkspaceLifecycleKind::get_preview_test_actor;
    req.actor_path.clear();
    const auto selected = lifecycle(0, req, patches);
    ASSERT_TRUE(selected.ok) << selected.diagnostic;
    EXPECT_EQ(selected.actor_path, "standalone_cr.utc.json");
    EXPECT_EQ(selected.content_revision, req.content_revision);
    EXPECT_TRUE(patches.empty());
    req.kind = WorkspaceLifecycleKind::set_preview_test_actor;
    {
        std::ifstream f{project / "rollnw.json"};
        const auto j = nlohmann::json::parse(f);
        EXPECT_EQ(j["preview"]["test_actor"], "shared/standalone_cr.utc.json");
    }

    for (const char* bad_path : {"placed_leaf.uti.json", "areas/one.caf.json", "missing.utc.json"}) {
        ++req.request;
        req.actor_path = bad_path;
        const auto rejected = lifecycle(0, req, patches);
        EXPECT_FALSE(rejected.ok) << bad_path;
    }
    {
        std::ifstream f{project / "rollnw.json"};
        const auto j = nlohmann::json::parse(f);
        EXPECT_EQ(j["preview"]["test_actor"], "shared/standalone_cr.utc.json");
    }

    // Without toolset_text_authoring enabled, lifecycle requests must be forbidden.
    transport.toolset_text_authoring = false;
    ++req.request;
    req.actor_path = "standalone_cr.utc.json";
    std::string encoded;
    ASSERT_TRUE(encode_workspace_lifecycle_requests({&req, 1}, {&encoded, 1}));
    send_wire(0, encoded);
    EXPECT_EQ(nlohmann::json::parse(receive_wire(0))["status"], "forbidden");
}

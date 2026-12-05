#include <nw/kernel/Kernel.hpp>
#include <nw/kernel/Strings.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/Door.hpp>
#include <nw/objects/Encounter.hpp>
#include <nw/objects/Item.hpp>
#include <nw/objects/Module.hpp>
#include <nw/objects/ObjectAreaModuleEdits.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/objects/ObjectText.hpp>
#include <nw/objects/Placeable.hpp>
#include <nw/objects/Sound.hpp>
#include <nw/objects/Store.hpp>
#include <nw/objects/Trigger.hpp>
#include <nw/objects/Waypoint.hpp>
#include <nw/server/catalog_views.hpp>
#include <nw/server/object_assignments.hpp>
#include <nw/server/propset_assignments.hpp>
#include <nw/server/text_assignments.hpp>
#include <nw/server/workspace_checkpoints.hpp>
#include <nw/server/workspace_operations.hpp>
#include <nw/smalls/GarbageCollector.hpp>
#include <nw/smalls/runtime.hpp>
#include <nw/util/scope_exit.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace {
using namespace nw;
using namespace nw::server;
using Json = nlohmann::json;

TEST(ObjectAreaModuleEdits, CapturePreparePublishAndRejectOutOfRangeOrStale)
{
    auto* area = kernel::objects().make<Area>();
    auto* mod = kernel::objects().make<Module>();
    ASSERT_TRUE(area && mod);
    scope_exit cleanup([&] {
        kernel::objects().destroy(area->handle());
        kernel::objects().destroy(mod->handle());
    });

    area->flags = AreaFlags::interior;
    area->weather.chance_rain = 25;
    area->weather.fog_clip_distance = 45.0f;
    area->pvp = 1;
    area->listen_check_mod = -2;
    mod->creator = 12;
    mod->xpscale = 10;
    mod->minutes_per_hour = 2;
    mod->entry_position = {1.0f, 2.0f, 3.0f};
    mod->entry_orientation = {0.0f, 1.0f, 0.0f};

    const std::array<ObjectAreaModuleTarget, 9> targets{{
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::flag_interior), 0},
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::flag_underground), 0},
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::flag_natural), 0},
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::chance_rain), 0},
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::fog_clip_distance), 0},
        {mod->handle(), ObjectNativeFieldKind::module, static_cast<uint8_t>(ObjectModuleField::xpscale), 0},
        {mod->handle(), ObjectNativeFieldKind::module, static_cast<uint8_t>(ObjectModuleField::entry_position), 1},
        {mod->handle(), ObjectNativeFieldKind::module, static_cast<uint8_t>(ObjectModuleField::entry_orientation), 0},
        {area->handle(), ObjectNativeFieldKind::area, static_cast<uint8_t>(ObjectAreaField::listen_check_mod), 0},
    }};

    std::array<ObjectAreaModuleAssignment, 9> captured{};
    std::string error;
    ASSERT_TRUE(capture_object_area_module_fields(targets, captured, error)) << error;
    EXPECT_EQ(captured[0].expected.integer, 1);
    EXPECT_EQ(captured[1].expected.integer, 0);
    EXPECT_EQ(captured[2].expected.integer, 0);
    EXPECT_EQ(captured[3].expected.integer, 25);
    EXPECT_TRUE(captured[4].expected.is_real);
    EXPECT_FLOAT_EQ(captured[4].expected.real, 45.0f);
    EXPECT_EQ(captured[5].expected.integer, 10);
    EXPECT_FLOAT_EQ(captured[6].expected.real, 2.0f);
    EXPECT_FLOAT_EQ(captured[7].expected.real, 0.0f);
    EXPECT_EQ(captured[8].expected.integer, -2);

    // Edit disjoint Area flags + weather + Module fields in one atomic batch.
    auto edits = captured;
    edits[0].desired.integer = 0; // clear interior
    edits[1].desired.integer = 1; // set underground
    edits[2].desired.integer = 1; // set natural
    edits[3].desired.integer = 80;
    edits[4].desired.real = 120.5f;
    edits[5].desired.integer = 50;
    edits[6].desired.real = 14.25f;
    edits[7].desired.real = -1.0f;
    edits[8].desired.integer = 15;

    PreparedObjectAreaModuleFields prepared;
    FieldEditFailure failure = FieldEditFailure::none;
    ASSERT_TRUE(prepare_object_area_module_fields(edits, kernel::services().generation(), prepared, error, &failure)) << error;
    EXPECT_EQ(failure, FieldEditFailure::none);
    ASSERT_TRUE(publish_object_area_module_fields(std::move(prepared)));

    EXPECT_EQ(area->flags, AreaFlags::underground | AreaFlags::natural);
    EXPECT_EQ(area->weather.chance_rain, 80);
    EXPECT_FLOAT_EQ(area->weather.fog_clip_distance, 120.5f);
    EXPECT_EQ(area->listen_check_mod, 15);
    EXPECT_EQ(mod->xpscale, 50);
    EXPECT_FLOAT_EQ(mod->entry_position.y, 14.25f);
    EXPECT_FLOAT_EQ(mod->entry_orientation.x, -1.0f);

    // Stale expected value fails with FieldEditFailure::value_changed and preserves live values.
    PreparedObjectAreaModuleFields stale_prepared;
    EXPECT_FALSE(prepare_object_area_module_fields(edits, kernel::services().generation(), stale_prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::value_changed);
    EXPECT_EQ(area->weather.chance_rain, 80);

    // Out-of-range integer fails with FieldEditFailure::unavailable.
    auto bad_int = captured[3];
    bad_int.expected.integer = 80;
    bad_int.desired.integer = 101;
    EXPECT_FALSE(prepare_object_area_module_fields({&bad_int, 1}, kernel::services().generation(), stale_prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    EXPECT_EQ(area->weather.chance_rain, 80);

    // Non-finite float fails with FieldEditFailure::unavailable.
    auto bad_float = captured[4];
    bad_float.expected.real = 120.5f;
    bad_float.desired.real = std::numeric_limits<float>::quiet_NaN();
    EXPECT_FALSE(prepare_object_area_module_fields({&bad_float, 1}, kernel::services().generation(), stale_prepared, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    EXPECT_FLOAT_EQ(area->weather.fog_clip_distance, 120.5f);
}

TEST(ObjectTextPlainAndResref, CapturePreparePublishAndRejectNonCanonicalResrefOrModuleComment)
{
    auto& runtime = kernel::runtime();
    auto* creature = kernel::objects().load<Creature>("wizard_pm");
    auto* area = kernel::objects().make<Area>();
    auto* mod = kernel::objects().make<Module>();
    ASSERT_TRUE(creature && area && mod);
    scope_exit cleanup([&] {
        kernel::objects().destroy(creature->handle());
        kernel::objects().destroy(area->handle());
        kernel::objects().destroy(mod->handle());
    });

    const auto descriptor_type = runtime.type_id("nwn1.propsets.CreatureDescriptor", false);
    const auto* descriptor_def = runtime.get_struct_def(descriptor_type);
    ASSERT_NE(descriptor_def, nullptr);
    const uint32_t subrace_idx = descriptor_def->field_index("subrace");
    const uint32_t on_spawn_idx = descriptor_def->field_index("on_spawn");
    ASSERT_LT(subrace_idx, descriptor_def->field_count);
    ASSERT_LT(on_spawn_idx, descriptor_def->field_count);

    uint32_t area_enter_idx = 0, mod_ver_idx = 0, mod_entry_idx = 0, mod_load_idx = 0;
    ASSERT_TRUE(resolve_native_string_field(ObjectTextStorage::area_script, "on_enter", area_enter_idx));
    ASSERT_TRUE(resolve_native_string_field(ObjectTextStorage::module_string, "min_game_version", mod_ver_idx));
    ASSERT_TRUE(resolve_native_string_field(ObjectTextStorage::module_resref, "entry_area", mod_entry_idx));
    ASSERT_TRUE(resolve_native_string_field(ObjectTextStorage::module_script, "on_load", mod_load_idx));

    const std::array<ObjectStringTarget, 7> targets{{
        {creature->handle(), ObjectStringSlot::propset_string, descriptor_type, subrace_idx},
        {creature->handle(), ObjectStringSlot::propset_resref, descriptor_type, on_spawn_idx},
        {area->handle(), ObjectStringSlot::area_script, {}, area_enter_idx},
        {mod->handle(), ObjectStringSlot::module_string, {}, mod_ver_idx},
        {mod->handle(), ObjectStringSlot::module_resref, {}, mod_entry_idx},
        {mod->handle(), ObjectStringSlot::module_script, {}, mod_load_idx},
        {mod->handle(), ObjectStringSlot::tag, {}, UINT32_MAX},
    }};
    std::array<ObjectStringAssignment, 7> captured{};
    std::string error;
    ASSERT_TRUE(capture_object_strings(targets, captured, error)) << error;

    auto edits = captured;
    edits[0].desired = "Moon Elf";
    edits[1].desired = "nw_c2_default9";
    edits[2].desired = "area_enter_01";
    edits[3].desired = "1.89";
    edits[4].desired = "start_area";
    edits[5].desired = "mod_on_load";
    edits[6].desired = "MOD_TAG_NEW";

    PreparedObjectStrings prepared;
    FieldEditFailure failure = FieldEditFailure::none;
    ASSERT_TRUE(prepare_object_strings(edits, kernel::services().generation(), prepared, error, &failure)) << error;
    ASSERT_TRUE(publish_object_strings(std::move(prepared)));

    EXPECT_EQ(area->scripts.on_enter.view(), "area_enter_01");
    EXPECT_EQ(mod->min_game_version, "1.89");
    EXPECT_EQ(mod->entry_area.view(), "start_area");
    EXPECT_EQ(mod->scripts.on_load.view(), "mod_on_load");
    EXPECT_EQ(mod->tag.view(), "MOD_TAG_NEW");

    std::array<ObjectStringAssignment, 7> reread{};
    ASSERT_TRUE(capture_object_strings(targets, reread, error)) << error;
    EXPECT_EQ(reread[0].expected, "Moon Elf");
    EXPECT_EQ(reread[1].expected, "nw_c2_default9");

    // Non-canonical ResRef (uppercase or >16 chars) must be rejected cleanly.
    auto bad_resref = reread[1];
    bad_resref.desired = "UPPERCASE_BAD";
    PreparedObjectStrings rejected;
    EXPECT_FALSE(prepare_object_strings({&bad_resref, 1}, kernel::services().generation(), rejected, error, &failure));
    EXPECT_EQ(failure, FieldEditFailure::unavailable);
    bad_resref.desired = "resref_longer_than_16_chars";
    EXPECT_FALSE(prepare_object_strings({&bad_resref, 1}, kernel::services().generation(), rejected, error, &failure));

    // Module comment must be rejected (IFO JSON has no comment field).
    const ObjectStringTarget bad_mod_comment{mod->handle(), ObjectStringSlot::comment};
    ObjectStringAssignment mod_comment_cap{};
    EXPECT_FALSE(capture_object_strings({&bad_mod_comment, 1}, {&mod_comment_cap, 1}, error));
}

TEST(AuthoredObjectChoices, AllElevenChoicePropertiesProduceStrictlyOrderedOptionsIncludingCurrent)
{
    auto& runtime = kernel::runtime();
    auto* sound = kernel::objects().make<Sound>();
    auto* creature = kernel::objects().load<Creature>("wizard_pm");
    auto* door = kernel::objects().load<Door>("door_ttr_002");
    auto* trigger = kernel::objects().make<Trigger>();
    auto* encounter = kernel::objects().make<Encounter>();
    auto* area = kernel::objects().make<Area>();
    ASSERT_TRUE(sound && creature && door && trigger && encounter && area);
    scope_exit cleanup([&] {
        for (auto h : {sound->handle(), creature->handle(), door->handle(), trigger->handle(), encounter->handle(), area->handle()}) {
            kernel::objects().destroy(h);
        }
    });

    // Set unusual current value on Creature gender (99) to verify fallback option insertion.
    const auto stats_type = runtime.type_id("nwn1.propsets.CreatureStats", false);
    const auto* stats_def = runtime.get_struct_def(stats_type);
    ASSERT_NE(stats_def, nullptr);
    ASSERT_TRUE(runtime.write_struct_value_field(runtime.find_propset_ref(stats_type, creature->handle()),
        stats_def, stats_def->field_index("gender"), smalls::Value::make_int(99)));

    std::vector<smalls::PropsetAssignmentDefinition> scalar_decls;
    std::vector<smalls::PropsetViewDefinition> view_decls;
    std::vector<smalls::ProfileRecordView> record_decls;
    std::string error;
    ASSERT_TRUE(runtime.profile_propset_assignments(scalar_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_replication_views(view_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(record_decls, error)) << error;
    PropsetViewBindings views;
    ASSERT_TRUE(declare_propset_views(runtime, 11, 1, view_decls, views, error, record_decls, scalar_decls)) << error;
    const auto& manifest = views.fields().manifest();
    const auto found = std::ranges::find(manifest.views, "authored_object_choices_v1", &PropsetInformationView::name);
    ASSERT_NE(found, manifest.views.end());
    const uint32_t choice_view = static_cast<uint32_t>(found - manifest.views.begin() + 1);

    const std::array<std::pair<ObjectHandle, int32_t>, 11> cases{{
        {sound->handle(), 1},
        {creature->handle(), 2},
        {creature->handle(), 3},
        {creature->handle(), 4},
        {trigger->handle(), 5},
        {door->handle(), 6},
        {trigger->handle(), 7},
        {encounter->handle(), 8},
        {area->handle(), 9},
        {area->handle(), 10},
        {sound->handle(), 11},
    }};
    for (const auto& [owner, prop] : cases) {
        ViewInterestMessage interest;
        interest.op = ViewInterestOp::open;
        interest.key = {ViewKind::information_records, {manifest.world, 0, 0}};
        interest.area = area->handle();
        interest.request = 1;
        interest.source_sequence = 1;
        interest.manifest_subscription = 1;
        interest.catalogue_generation = 1;
        interest.propset_generation = manifest.generation;
        interest.records = {{owner, choice_view, uint8_t(smalls::PropsetClient::toolset), {prop}}};
        InformationRecordsView captured;
        ASSERT_TRUE(capture_workspace_information_records(manifest, interest, ViewContext{manifest.world, 2, 1}, captured, error))
            << "property=" << prop << " error=" << error;
        ASSERT_EQ(captured.results.size(), 1u);
        const auto& res = captured.results.front();
        ASSERT_GT(res.total, 0u) << "property=" << prop;
        // Verify option keys are non-decreasing and current value is advertised.
        int32_t prev_opt = -1;
        int32_t current = -1;
        bool saw_current = false;
        uint32_t seen = 0;
        for (const auto& page : res.pages) {
            const uint32_t count = std::min(smalls::record_snapshot_page_limit, res.total - seen);
            for (uint32_t i = 0; i < count; ++i) {
                const int32_t opt = page.integers[1 * count + i];
                const int32_t cur = page.integers[2 * count + i];
                if (seen + i == 0) { current = cur; }
                EXPECT_EQ(cur, current) << "property=" << prop;
                EXPECT_GE(opt, prev_opt) << "property=" << prop;
                prev_opt = opt;
                if (opt == cur) { saw_current = true; }
            }
            seen += count;
        }
        EXPECT_TRUE(saw_current) << "property=" << prop << " current=" << current;
        if (prop == 2) {
            EXPECT_EQ(current, 99);
        }
    }
}

TEST(WorkspaceCheckpointsAreaModuleAndStrings, CommitCheckpointReloadUndoRedoAndValidation)
{
    auto& runtime = kernel::runtime();
    auto* area = kernel::objects().make<Area>();
    auto* mod = kernel::objects().make<Module>();
    auto* creature = kernel::objects().load<Creature>("wizard_pm");
    ASSERT_TRUE(area && mod && creature);
    scope_exit cleanup([&] {
        kernel::objects().destroy(area->handle());
        kernel::objects().destroy(mod->handle());
        kernel::objects().destroy(creature->handle());
    });

    area->resref = Resref{"edit_area"};
    area->flags = AreaFlags::interior;
    area->weather.chance_rain = 10;
    area->weather.fog_clip_distance = 40.0f;
    area->pvp = 0;
    area->scripts.on_enter = Resref{"old_enter"};
    creature->uuid = *uuids::uuid::from_string("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
    area->creatures.push_back(creature);

    mod->areas = Vector<Resref>{Resref{"edit_area"}};
    mod->tag = kernel::strings().intern("OLD_MOD_TAG");
    mod->min_game_version = "1.69";
    mod->entry_area = Resref{"edit_area"};
    mod->entry_position = {1.0f, 2.0f, 3.0f};
    mod->entry_orientation = {1.0f, 0.0f, 0.0f};
    mod->minutes_per_hour = 2;
    mod->start_month = 6;
    mod->start_day = 1;
    mod->scripts.on_load = Resref{"old_mod_load"};

    Json area_json, mod_json;
    serialize(area, area_json);
    ASSERT_TRUE(Module::serialize(mod, mod_json));

    std::vector<smalls::PropsetAssignmentDefinition> scalar_decls;
    std::vector<smalls::PropsetViewDefinition> view_decls;
    std::vector<smalls::TextAssignmentDefinition> text_decls;
    std::string error;
    ASSERT_TRUE(runtime.profile_propset_assignments(scalar_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_replication_views(view_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_text_assignments(text_decls, error)) << error;
    PropsetViewBindings views;
    TextBindings tbindings;
    ASSERT_TRUE(declare_propset_views(runtime, 77, 1, view_decls, views, error, {}, scalar_decls)) << error;
    const auto& pbindings = views.fields();
    ASSERT_TRUE(declare_text_assignments(runtime, 77, 1, text_decls, tbindings, error)) << error;

    const auto find_pfield = [&](std::string_view schema, std::string_view field) -> std::pair<uint32_t, uint32_t> {
        const auto& schemas = pbindings.manifest().schemas;
        const auto s = std::ranges::find(schemas, schema, &PropsetSchema::name);
        EXPECT_NE(s, schemas.end()) << schema;
        const auto f = std::ranges::find(s->fields, field, &PropsetSchemaField::name);
        EXPECT_NE(f, s->fields.end()) << schema << "." << field;
        return {static_cast<uint32_t>(s - schemas.begin() + 1), static_cast<uint32_t>(f - s->fields.begin() + 1)};
    };
    const auto find_tfield = [&](std::string_view name) -> uint32_t {
        const auto f = std::ranges::find(tbindings.fields(), name, &TextFieldDescription::name);
        EXPECT_NE(f, tbindings.fields().end()) << name;
        return static_cast<uint32_t>(f - tbindings.fields().begin() + 1);
    };

    const auto [area_schema, area_flag_int] = find_pfield("core.area.AreaFields", "flag_interior");
    const auto [area_schema2, area_flag_ug] = find_pfield("core.area.AreaFields", "flag_underground");
    const auto [area_schema3, area_fog] = find_pfield("core.area.AreaFields", "fog_clip_distance");
    const auto [mod_schema, mod_xpscale] = find_pfield("core.module.ModuleFields", "xpscale");
    const auto [mod_schema2, mod_pos] = find_pfield("core.module.ModuleFields", "entry_position");
    const auto [cstats_schema, cstats_skills] = find_pfield("nwn1.propsets.CreatureStats", "skills");
    ASSERT_EQ(area_schema, area_schema2);
    ASSERT_EQ(area_schema, area_schema3);
    ASSERT_EQ(mod_schema, mod_schema2);

    const uint32_t f_area_enter = find_tfield("area.on_enter");
    const uint32_t f_mod_tag = find_tfield("object_tag");
    const uint32_t f_mod_ver = find_tfield("module.min_game_version");
    const uint32_t f_mod_load = find_tfield("module.on_load");
    const uint32_t f_subrace = find_tfield("nwn1.propsets.CreatureDescriptor.subrace");
    const uint32_t f_on_spawn = find_tfield("nwn1.propsets.CreatureDescriptor.on_spawn");

    std::string area_bytes = area_json.dump();
    std::string mod_bytes = mod_json.dump();
    const std::array<WorkspaceIdentitySource, 2> raw_id_sources{{
        {{area->handle(), 1, SerializationProfile::instance}, "areas/edit_area.caf.json", area_bytes},
        {{mod->handle(), 2, SerializationProfile::instance}, "module.ifo.json", mod_bytes},
    }};
    PreparedWorkspaceIdentities prepared_ids;
    ASSERT_TRUE(prepare_workspace_identities(kernel::objects(), 77, raw_id_sources, prepared_ids, error)) << error;
    for (const auto& change : prepared_ids.changes()) {
        if (change.path == "areas/edit_area.caf.json") { area_bytes = change.bytes; }
        if (change.path == "module.ifo.json") { mod_bytes = change.bytes; }
    }
    std::vector<WorkspaceDocumentIdentities> identities(2);
    ASSERT_TRUE(publish_workspace_identities(kernel::objects(), 77, std::move(prepared_ids), identities));
    const std::array<WorkspaceIdentitySource, 2> id_sources{{
        {{area->handle(), 1, SerializationProfile::instance}, "areas/edit_area.caf.json", area_bytes},
        {{mod->handle(), 2, SerializationProfile::instance}, "module.ifo.json", mod_bytes},
    }};

    WorkspaceCheckpointSources sources;
    ASSERT_TRUE(prepare_workspace_checkpoint_sources(kernel::objects(), 77, id_sources, identities, sources, error)) << error;

    PropsetVersions pversions;
    ObjectFieldVersions tversions;
    ASSERT_TRUE(bind_propset_versions(runtime, pbindings, {}, pversions, error)) << error;
    ASSERT_TRUE(bind_object_field_versions(runtime, tbindings, {}, tversions, error)) << error;

    std::vector<PropsetRequestedField> pgrants{
        {{area->handle(), area_schema, area_flag_int}, 0, 1},
        {{area->handle(), area_schema, area_flag_ug}, 0, 1},
        {{area->handle(), area_schema, area_fog}, 0, 1},
        {{mod->handle(), mod_schema, mod_xpscale}, 0, 1},
        {{mod->handle(), mod_schema, mod_pos}, 0, 3},
    };
    std::ranges::sort(pgrants, [](const PropsetRequestedField& a, const PropsetRequestedField& b) {
        return a.target < b.target;
    });
    const std::array<PropsetGrantedField, 1> agrants{{{creature->handle(), cstats_schema, cstats_skills}}};
    std::vector<TextFieldSelection> tgrants{
        {area->handle(), f_area_enter, plain_text_selector},
        {mod->handle(), f_mod_tag, plain_text_selector},
        {mod->handle(), f_mod_ver, plain_text_selector},
        {mod->handle(), f_mod_load, plain_text_selector},
        {creature->handle(), f_subrace, plain_text_selector},
        {creature->handle(), f_on_spawn, plain_text_selector},
    };
    std::ranges::sort(tgrants);

    ObjectAssignmentBatch batch;
    ASSERT_TRUE(capture_object_assignments(runtime, kernel::strings(), pbindings, tbindings,
        pgrants, tgrants, pversions, tversions, pgrants, tgrants, batch, error))
        << error;
    ASSERT_TRUE(capture_propset_array_assignments(runtime, pbindings, agrants, pversions, agrants, batch.arrays, error))
        << error;

    // Modify every captured field!
    auto set_p_int = [&](ObjectHandle owner, uint32_t schema, uint32_t field, int32_t value) {
        for (const auto& f : batch.propsets.fields) {
            if (f.primitive == smalls::PropsetPrimitive::integer
                && f.target.owner == owner && f.target.schema == schema && f.target.field == field) {
                batch.propsets.desired.integers[f.offset] = value;
                return;
            }
        }
        ADD_FAILURE() << "Missing integer field " << schema << "." << field;
    };
    auto set_p_real = [&](ObjectHandle owner, uint32_t schema, uint32_t field, size_t elem, float value) {
        for (const auto& f : batch.propsets.fields) {
            if (f.primitive == smalls::PropsetPrimitive::real
                && f.target.owner == owner && f.target.schema == schema && f.target.field == field) {
                batch.propsets.desired.reals[f.offset + elem] = value;
                return;
            }
        }
        ADD_FAILURE() << "Missing real field " << schema << "." << field;
    };
    auto set_str = [&](ObjectHandle owner, uint32_t field, std::string value) {
        for (auto& s : batch.strings) {
            if (s.target.owner == owner && s.target.field == field) {
                s.desired = std::move(value);
                return;
            }
        }
        ADD_FAILURE() << "Missing string field " << field;
    };

    set_p_int(area->handle(), area_schema, area_flag_int, 0);
    set_p_int(area->handle(), area_schema, area_flag_ug, 1);
    set_p_int(mod->handle(), mod_schema, mod_xpscale, 42);
    set_p_real(area->handle(), area_schema, area_fog, 0, 95.5f);
    set_p_real(mod->handle(), mod_schema, mod_pos, 1, 12.75f);
    ASSERT_GT(batch.arrays.expected.integers.size(), 0u);
    batch.arrays.desired.integers = batch.arrays.expected.integers;
    batch.arrays.desired.integers[0] = 17;
    batch.arrays.fields[0].after_offset = batch.arrays.fields[0].before_offset;
    batch.arrays.fields[0].after_count = batch.arrays.fields[0].before_count;
    set_str(area->handle(), f_area_enter, "new_enter");
    set_str(mod->handle(), f_mod_tag, "NEW_MOD_TAG");
    set_str(mod->handle(), f_mod_ver, "1.89");
    set_str(mod->handle(), f_mod_load, "new_mod_load");
    set_str(creature->handle(), f_subrace, "Sun Elf");
    set_str(creature->handle(), f_on_spawn, "nw_c2_default9");

    PreparedObjectAssignments prepared;
    AdmissionFailure failure = AdmissionFailure::none;
    ASSERT_TRUE(prepare_object_assignments(runtime, kernel::strings(), pbindings, tbindings,
        pgrants, tgrants, pversions, tversions, batch, prepared, error, &failure,
        {}, {}, {}, {}, nullptr, {}, {}, agrants))
        << error;
    WorkspaceObjectOperations op;
    ASSERT_TRUE(capture_workspace_operations(runtime, pbindings, tbindings, identities, prepared.effects(), op, error)) << error;

    // Prepare checkpoint BEFORE publishing native assignments (matches production commit transaction order).
    PreparedWorkspaceCheckpointUpdates ckpt;
    ASSERT_TRUE(prepare_workspace_checkpoint_updates(runtime, kernel::strings(), identities, op, sources, ckpt, error)) << error;
    std::vector<WorkspaceDirtyDocument> dirty;
    for (const auto& doc : ckpt.documents()) {
        dirty.push_back({doc.path, doc.base_digest, 1, 1, doc.checkpoint_bytes});
    }
    ObjectAssignmentEffects effects;
    ASSERT_TRUE(publish_object_assignments(runtime, kernel::strings(), pversions, tversions, std::move(prepared), effects));
    ASSERT_TRUE(publish_workspace_checkpoint_updates(sources, std::move(ckpt)));
    std::vector<WorkspaceChange> changes;
    ASSERT_TRUE(encode_workspace_checkpoint_sources(dirty, sources, changes, error)) << error;
    ASSERT_EQ(changes.size(), 2u);

    const auto find_doc = [&](std::string_view p) -> Json {
        const auto it = std::ranges::find(changes, p, &WorkspaceChange::path);
        EXPECT_NE(it, changes.end()) << p;
        return Json::parse(it->bytes);
    };
    const Json saved_area = find_doc("areas/edit_area.caf.json");
    const Json saved_mod = find_doc("module.ifo.json");

    EXPECT_EQ(saved_area.at("flags").get<uint32_t>(), static_cast<uint32_t>(AreaFlags::underground));
    EXPECT_FLOAT_EQ(saved_area.at("weather").at("fog_clip_distance").get<float>(), 95.5f);
    EXPECT_EQ(saved_area.at("scripts").at("on_enter").get_ref<const std::string&>(), "new_enter");
    EXPECT_EQ(saved_area.at("creatures")[0].at("nwn1.propsets.CreatureDescriptor").at("subrace").get_ref<const std::string&>(), "Sun Elf");
    EXPECT_EQ(saved_area.at("creatures")[0].at("nwn1.propsets.CreatureDescriptor").at("on_spawn").get_ref<const std::string&>(), "nw_c2_default9");
    EXPECT_EQ(saved_area.at("creatures")[0].at("nwn1.propsets.CreatureStats").at("skills")[0].get<int32_t>(), 17);

    EXPECT_EQ(saved_mod.at("tag").get_ref<const std::string&>(), "NEW_MOD_TAG");
    EXPECT_EQ(saved_mod.at("min_game_version").get_ref<const std::string&>(), "1.89");
    EXPECT_EQ(saved_mod.at("scripts").at("on_load").get_ref<const std::string&>(), "new_mod_load");
    EXPECT_EQ(saved_mod.at("xpscale").get<int32_t>(), 42);
    EXPECT_FLOAT_EQ(saved_mod.at("entry_position")[1].get<float>(), 12.75f);

    // Reload fresh Area and Module from saved JSON to prove exact roundtrip!
    auto* reloaded_area = kernel::objects().make<Area>();
    auto* reloaded_mod = kernel::objects().make<Module>();
    ASSERT_TRUE(reloaded_area && reloaded_mod);
    scope_exit reload_cleanup([&] {
        kernel::objects().destroy(reloaded_area->handle());
        kernel::objects().destroy(reloaded_mod->handle());
    });
    ASSERT_TRUE(deserialize(reloaded_area, saved_area));
    ASSERT_TRUE(Module::deserialize(reloaded_mod, saved_mod));
    EXPECT_EQ(reloaded_area->flags, AreaFlags::underground);
    EXPECT_FLOAT_EQ(reloaded_area->weather.fog_clip_distance, 95.5f);
    EXPECT_EQ(reloaded_area->scripts.on_enter.view(), "new_enter");
    EXPECT_EQ(reloaded_mod->tag.view(), "NEW_MOD_TAG");
    EXPECT_EQ(reloaded_mod->min_game_version, "1.89");
    EXPECT_EQ(reloaded_mod->scripts.on_load.view(), "new_mod_load");
    EXPECT_EQ(reloaded_mod->xpscale, 42);
    EXPECT_FLOAT_EQ(reloaded_mod->entry_position.y, 12.75f);

    // Profile validation rejects negative fog_clip_distance!
    const std::array<PropsetRequestedField, 1> fog_grant{{{{area->handle(), area_schema, area_fog}, 0, 1}}};
    ObjectAssignmentBatch bad_batch;
    ASSERT_TRUE(capture_object_assignments(runtime, kernel::strings(), pbindings, tbindings,
        fog_grant, {}, pversions, tversions, fog_grant, {}, bad_batch, error))
        << error;
    bad_batch.propsets.desired.reals[0] = -1.0f;
    PreparedObjectAssignments bad_prepared;
    EXPECT_FALSE(prepare_object_assignments(runtime, kernel::strings(), pbindings, tbindings,
        fog_grant, {}, pversions, tversions, bad_batch, bad_prepared, error, &failure));
    EXPECT_FLOAT_EQ(area->weather.fog_clip_distance, 95.5f);
}

TEST(ObjectTextPlainAndResref, PreparedPropsetStringSurvivesFullGCAndDiscardLeaksZeroRoots)
{
    auto& runtime = kernel::runtime();
    auto* creature = kernel::objects().load<Creature>("wizard_pm");
    ASSERT_NE(creature, nullptr);
    scope_exit cleanup([&] { kernel::objects().destroy(creature->handle()); });

    const auto desc_type = runtime.type_id("nwn1.propsets.CreatureDescriptor", false);
    const auto* desc_def = runtime.get_struct_def(desc_type);
    ASSERT_NE(desc_def, nullptr);
    const uint32_t subrace_field = desc_def->field_index("subrace");
    ASSERT_NE(subrace_field, UINT32_MAX);

    const ObjectStringTarget target{creature->handle(), ObjectStringSlot::propset_string, desc_type, subrace_field};
    ObjectStringAssignment captured{};
    std::string error;
    ASSERT_TRUE(capture_object_strings({&target, 1}, {&captured, 1}, error)) << error;

    const size_t baseline_roots = runtime.pinned_root_count();
    const std::string expected_payload = "GC_Protected_Subrace_Payload_0123456789";

    // 1. Prepare, force minor + major GC + heap pressure, move-construct, GC again, then publish.
    {
        auto edit = captured;
        edit.desired = expected_payload;
        PreparedObjectStrings prepared;
        FieldEditFailure failure = FieldEditFailure::none;
        ASSERT_TRUE(prepare_object_strings({&edit, 1}, kernel::services().generation(), prepared, error, &failure)) << error;
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots + 1);

        runtime.gc()->collect_minor();
        runtime.gc()->collect_major();
        for (int i = 0; i < 64; ++i) {
            (void)runtime.alloc_string("Overwrite_Freed_Heap_Slot_Garbage_Payload_" + std::to_string(i));
        }
        runtime.gc()->collect_minor();
        runtime.gc()->collect_major();

        PreparedObjectStrings moved{std::move(prepared)};
        EXPECT_FALSE(prepared.ready());
        EXPECT_TRUE(moved.ready());
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots + 1);
        runtime.gc()->collect_major();

        ASSERT_TRUE(publish_object_strings(std::move(moved)));
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots);
    }

    ObjectStringAssignment after_publish{};
    ASSERT_TRUE(capture_object_strings({&target, 1}, {&after_publish, 1}, error)) << error;
    EXPECT_EQ(after_publish.expected, expected_payload);

    // 2. Discard without publishing leaks zero roots.
    {
        auto discard_edit = after_publish;
        discard_edit.desired = "Discarded_Never_Published_Subrace";
        PreparedObjectStrings discarded;
        ASSERT_TRUE(prepare_object_strings({&discard_edit, 1}, kernel::services().generation(), discarded, error)) << error;
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots + 1);
    }
    EXPECT_EQ(runtime.pinned_root_count(), baseline_roots);

    // 3. Move-assigning over an existing prepared token releases the prior root cleanly.
    {
        auto edit_a = after_publish;
        edit_a.desired = "Subrace_A";
        auto edit_b = after_publish;
        edit_b.desired = "Subrace_B";
        PreparedObjectStrings token_a, token_b;
        ASSERT_TRUE(prepare_object_strings({&edit_a, 1}, kernel::services().generation(), token_a, error)) << error;
        ASSERT_TRUE(prepare_object_strings({&edit_b, 1}, kernel::services().generation(), token_b, error)) << error;
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots + 2);
        token_a = std::move(token_b);
        EXPECT_EQ(runtime.pinned_root_count(), baseline_roots + 1);
    }
    EXPECT_EQ(runtime.pinned_root_count(), baseline_roots);
}

TEST(AuthoredObjectChoices, SoundTimesChoicesAndDetailsMatchUtsSpecification)
{
    auto& runtime = kernel::runtime();
    auto* area = kernel::objects().make<Area>();
    auto* sound = kernel::objects().make<Sound>();
    ASSERT_TRUE(area && sound);
    scope_exit cleanup([&] {
        kernel::objects().destroy(sound->handle());
        kernel::objects().destroy(area->handle());
    });
    runtime.init_object_propsets(sound->handle());

    const auto sound_type = runtime.type_id("nwn1.propsets.SoundState", false);
    const auto* sound_def = runtime.get_struct_def(sound_type);
    ASSERT_NE(sound_def, nullptr);
    const uint32_t times_field = sound_def->field_index("times");
    ASSERT_NE(times_field, UINT32_MAX);

    std::vector<smalls::PropsetAssignmentDefinition> scalar_decls;
    std::vector<smalls::PropsetViewDefinition> view_decls;
    std::vector<smalls::ProfileRecordView> record_decls;
    std::string error;
    ASSERT_TRUE(runtime.profile_propset_assignments(scalar_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_replication_views(view_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(record_decls, error)) << error;
    PropsetViewBindings views;
    ASSERT_TRUE(declare_propset_views(runtime, 19, 1, view_decls, views, error, record_decls, scalar_decls)) << error;
    const auto& manifest = views.fields().manifest();

    const auto choice_it = std::ranges::find(manifest.views, "authored_object_choices_v1", &PropsetInformationView::name);
    const auto details_it = std::ranges::find(manifest.views, "authored_object_details_v3", &PropsetInformationView::name);
    ASSERT_NE(choice_it, manifest.views.end());
    ASSERT_NE(details_it, manifest.views.end());
    const uint32_t choice_view = static_cast<uint32_t>(choice_it - manifest.views.begin() + 1);
    const uint32_t details_view = static_cast<uint32_t>(details_it - manifest.views.begin() + 1);

    const std::array<std::string_view, 4> expected_labels{"Specific Hours", "Day", "Night", "Always"};
    for (int32_t value = 0; value < 4; ++value) {
        ASSERT_TRUE(runtime.write_struct_value_field(
            runtime.find_propset_ref(sound_type, sound->handle()), sound_def, times_field, smalls::Value::make_int(value)));

        // Verify authored_object_choices_v1 option labels and current value.
        ViewInterestMessage choice_req;
        choice_req.op = ViewInterestOp::open;
        choice_req.key = {ViewKind::information_records, {manifest.world, 0, 0}};
        choice_req.area = area->handle();
        choice_req.request = 1;
        choice_req.source_sequence = 1;
        choice_req.manifest_subscription = 1;
        choice_req.catalogue_generation = 1;
        choice_req.propset_generation = manifest.generation;
        choice_req.records = {{sound->handle(), choice_view, uint8_t(smalls::PropsetClient::toolset), {11}}};
        InformationRecordsView choice_out;
        ASSERT_TRUE(capture_workspace_information_records(manifest, choice_req, ViewContext{manifest.world, 2, 1}, choice_out, error)) << error;
        ASSERT_EQ(choice_out.results.size(), 1u);
        ASSERT_EQ(choice_out.results[0].total, 4u);
        const auto& cpage = choice_out.results[0].pages[0];
        for (uint32_t opt = 0; opt < 4; ++opt) {
            EXPECT_EQ(cpage.integers[1 * 4 + opt], static_cast<int32_t>(opt));
            EXPECT_EQ(cpage.integers[2 * 4 + opt], value);
            EXPECT_EQ(cpage.strings[opt], expected_labels[opt]);
        }

        // Verify authored_object_details_v3 displays exact UTS label and choice_current.
        ViewInterestMessage details_req = choice_req;
        details_req.records = {{sound->handle(), details_view, uint8_t(smalls::PropsetClient::toolset), {0}}};
        InformationRecordsView details_out;
        ASSERT_TRUE(capture_workspace_information_records(manifest, details_req, ViewContext{manifest.world, 2, 1}, details_out, error)) << error;
        ASSERT_EQ(details_out.results.size(), 1u);
        const uint32_t count = details_out.results[0].total;
        ASSERT_EQ(details_out.results[0].pages.size(), 1u);
        const auto& dpage = details_out.results[0].pages[0];
        bool found_times = false;
        for (uint32_t r = 0; r < count; ++r) {
            if (dpage.strings[1 * count + r] == "Times") {
                found_times = true;
                EXPECT_EQ(dpage.strings[2 * count + r], expected_labels[static_cast<size_t>(value)]);
                // choice_property is integer col 6 (after field, scalar_value, scalar_min, scalar_max, scalar_element, scalar_editor)
                EXPECT_EQ(dpage.integers[6 * count + r], 11);
                EXPECT_EQ(dpage.integers[7 * count + r], value);
            }
        }
        EXPECT_TRUE(found_times);
    }
}

TEST(AreaColorDetails, ExposeAllSixRgbFieldsWithBoundsAndRejectOutOfRange)
{
    auto& runtime = kernel::runtime();
    auto* area = kernel::objects().make<Area>();
    ASSERT_NE(area, nullptr);
    scope_exit cleanup([&] { kernel::objects().destroy(area->handle()); });

    area->weather.color_sun_ambient = 0x112233u;
    area->weather.color_sun_diffuse = 0x445566u;
    area->weather.color_sun_fog = 0x778899u;
    area->weather.color_moon_ambient = 0x223344u;
    area->weather.color_moon_diffuse = 0x556677u;
    area->weather.color_moon_fog = 0x8899AAu;

    std::vector<smalls::PropsetAssignmentDefinition> scalar_decls;
    std::vector<smalls::PropsetViewDefinition> view_decls;
    std::vector<smalls::ProfileRecordView> record_decls;
    std::string error;
    ASSERT_TRUE(runtime.profile_propset_assignments(scalar_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_replication_views(view_decls, error)) << error;
    ASSERT_TRUE(runtime.profile_record_views(record_decls, error)) << error;
    PropsetViewBindings views;
    ASSERT_TRUE(declare_propset_views(runtime, 23, 1, view_decls, views, error, record_decls, scalar_decls)) << error;
    const auto& manifest = views.fields().manifest();

    const auto details_it = std::ranges::find(manifest.views, "authored_object_details_v3", &PropsetInformationView::name);
    ASSERT_NE(details_it, manifest.views.end());
    const uint32_t details_view = static_cast<uint32_t>(details_it - manifest.views.begin() + 1);

    ViewInterestMessage req;
    req.op = ViewInterestOp::open;
    req.key = {ViewKind::information_records, {manifest.world, 0, 0}};
    req.area = area->handle();
    req.request = 1;
    req.source_sequence = 1;
    req.manifest_subscription = 1;
    req.catalogue_generation = 1;
    req.propset_generation = manifest.generation;
    req.records = {{area->handle(), details_view, uint8_t(smalls::PropsetClient::toolset), {0}}};

    InformationRecordsView out;
    ASSERT_TRUE(capture_workspace_information_records(manifest, req, ViewContext{manifest.world, 2, 1}, out, error)) << error;
    ASSERT_EQ(out.results.size(), 1u);
    const uint32_t count = out.results[0].total;
    ASSERT_EQ(out.results[0].pages.size(), 1u);
    const auto& page = out.results[0].pages[0];

    struct ExpectedColorRow {
        std::string_view label;
        std::string_view field;
        int32_t value;
    };
    const std::array<ExpectedColorRow, 6> expected{{
        {"Sun Ambient Color", "color_sun_ambient", 0x112233},
        {"Sun Diffuse Color", "color_sun_diffuse", 0x445566},
        {"Sun Fog Color", "color_sun_fog", 0x778899},
        {"Moon Ambient Color", "color_moon_ambient", 0x223344},
        {"Moon Diffuse Color", "color_moon_diffuse", 0x556677},
        {"Moon Fog Color", "color_moon_fog", 0x8899AA},
    }};
    for (const auto& exp : expected) {
        bool found = false;
        for (uint32_t r = 0; r < count; ++r) {
            if (page.strings[1 * count + r] == exp.label) {
                found = true;
                EXPECT_EQ(page.strings[0 * count + r], "Lighting");
                EXPECT_EQ(page.strings[4 * count + r], "core.area.AreaFields");
                EXPECT_EQ(page.strings[5 * count + r], exp.field);
                EXPECT_EQ(page.integers[1 * count + r], exp.value);
                EXPECT_EQ(page.integers[2 * count + r], 0);
                EXPECT_EQ(page.integers[3 * count + r], 0xFFFFFF);
                EXPECT_EQ(page.integers[5 * count + r], 2); // details_editor_integer
            }
        }
        EXPECT_TRUE(found) << "Missing Area color Details row: " << exp.label;
    }

    // Out-of-range values (> 0xFFFFFF or < 0) must be rejected cleanly.
    const ObjectAreaModuleTarget color_target{area->handle(), ObjectNativeFieldKind::area,
        static_cast<uint8_t>(ObjectAreaField::color_sun_ambient), 0};
    ObjectAreaModuleAssignment cap{};
    ASSERT_TRUE(capture_object_area_module_fields({&color_target, 1}, {&cap, 1}, error)) << error;
    PreparedObjectAreaModuleFields rejected;
    FieldEditFailure failure = FieldEditFailure::none;
    cap.desired.integer = 0x1000000;
    EXPECT_FALSE(prepare_object_area_module_fields({&cap, 1}, kernel::services().generation(), rejected, error, &failure));
    cap.desired.integer = -1;
    EXPECT_FALSE(prepare_object_area_module_fields({&cap, 1}, kernel::services().generation(), rejected, error, &failure));
    EXPECT_EQ(area->weather.color_sun_ambient, 0x112233u);
}

} // namespace

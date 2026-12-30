#include "runtime.hpp"

#include "../kernel/Kernel.hpp"
#include "../kernel/ProfileNativeSupport.hpp"
#include "../kernel/Strings.hpp"
#include "../log.hpp"
#include "../objects/ObjectManager.hpp"
#include "../objects/equipment_changes.hpp"
#include "../resources/StaticDirectory.hpp"
#include "../rules/combat_scheduler.hpp"
#include "../util/macros.hpp"
#include "../util/platform.hpp"
#include "../util/profile.hpp"
#include "../util/scope_exit.hpp"
#include "AstCompiler.hpp"
#include "AstResolver.hpp"
#include "BytecodeVerifier.hpp"
#include "Context.hpp"
#include "DelayedCommands.hpp"
#include "NullVisitor.hpp"
#include "ObjectValueComponent.hpp"
#include "PropsetPool.hpp"
#include "Smalls.hpp"
#include "Token.hpp"
#include "TypeResolver.hpp"
#include "Validator.hpp"
#include "VirtualMachine.hpp"
#include "data_transform.hpp"
#include "stdlib.hpp"

#include "xxhash/xxh3.h"
#include <absl/hash/hash.h>
#include <absl/strings/str_cat.h>
#include <fmt/core.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

namespace nw::smalls {

namespace {

bool function_has_signature(const Runtime& runtime,
    const CompiledFunction* function,
    std::span<const TypeID> parameters,
    TypeID result)
{
    if (!function || function->param_count != parameters.size()
        || function->return_type != result) {
        return false;
    }
    for (size_t index = 0; index < parameters.size(); ++index) {
        if (runtime.get_function_param_type(function->function_type, index)
            != parameters[index]) {
            return false;
        }
    }
    return true;
}

} // namespace

// == Runtime =================================================================
// ============================================================================

const std::type_index Runtime::type_index{typeid(Runtime)};

Runtime::ScopedRoots::ScopedRoots(Runtime& runtime, size_t expected_roots)
    : runtime_{&runtime}
    , marker_{runtime.stack_.size()}
{
    CHECK_F(expected_roots <= runtime.stack_.max_size() - marker_,
        "Runtime root stack capacity overflow");
    runtime.stack_.reserve(marker_ + expected_roots);
}

Runtime::ScopedRoots::~ScopedRoots() noexcept
{
    CHECK_F(runtime_ != nullptr, "Runtime root scope has no runtime");
    CHECK_F(runtime_->stack_.size() >= marker_,
        "Runtime root stack shrank below its scope marker");
    runtime_->stack_.resize(marker_);
}

void Runtime::ScopedRoots::add(Value value)
{
    CHECK_F(runtime_ != nullptr, "Runtime root scope has no runtime");
    CHECK_F(!runtime_->gc_ || !runtime_->gc_->runtime_stack_scan_active(),
        "Runtime root stack cannot grow while the garbage collector scans it");
    runtime_->stack_.push_back(value);
}

Runtime::Runtime(MemoryResource* scope)
    : Service(scope)
    , propsets_{std::make_unique<PropsetPoolManager>()}
    , type_table_(scope)
    , gc_{std::make_unique<GarbageCollector>(&heap_, this)}
    , vm_{std::make_unique<VirtualMachine>()}
    , arena_(MB(256))
    , scope_(&arena_)
    , resman_{nw::kernel::global_allocator(), &kernel::resman()}
{
    void* mem = allocator()->allocate(sizeof(Context), alignof(Context));
    diagnostic_context_ = new (mem) Context();
    diagnostic_context_->arena = &arena_;
    diagnostic_context_->scope = &scope_;
    diagnostic_context_->config = diagnostic_config_;
    gc_->set_vm(vm_.get());
}

Runtime::~Runtime()
{
    LOG_F(INFO, "[runtime] Runtime destructor starting");
    cancel_delayed_commands();

    // Destroy VM and GC first to release any references before cleaning up
    // objects they might point to.
    vm_.reset();
    gc_.reset();
    propsets_.reset();

    // Scripts and diagnostic_context_ are placement-new'd into arena memory,
    // so we must call destructors explicitly before the arena is destroyed.
    for (auto& [name, script] : modules_) {
        if (script) {
            script->~Script();
        }
    }

    if (diagnostic_context_) {
        diagnostic_context_->~Context();
        diagnostic_context_ = nullptr;
    }

    // All other containers (modules_, bytecode_cache_, etc.) are automatically
    // destroyed by their destructors in reverse declaration order.

    LOG_F(INFO, "[runtime] Runtime destructor completed");
}

void Runtime::initialize(nw::kernel::ServiceInitTime time)
{
    if (time == nw::kernel::ServiceInitTime::kernel_start || time == kernel::ServiceInitTime::module_pre_load) {
        const bool language_only = kernel::services().mode() == kernel::ServiceMode::language;

        LOG_F(INFO, "[runtime] Initializing Runtime and registering internal types");
        register_internal_types();
        register_core_prelude(*this);
        register_core_test(*this);
        register_core_types(*this);
        register_core_string(*this);
        register_core_array(*this);
        register_core_map(*this);
        register_core_math(*this);
        register_core_time(*this);
        register_core_effects(*this);
        register_core_item(*this);
        register_core_object(*this);
        register_core_area(*this);
        register_core_replication(*this);
        register_core_creature(*this);
        register_core_door(*this);
        register_core_placeable(*this);
        register_core_module(*this);
        register_core_journal(*this);
        register_core_combat(*this);
        register_core_visual(*this);
        register_core_terrain(*this);

        if (language_only) {
            return;
        }

        const auto& profile_root = *kernel::config().profile();
        if (const auto* support = find_profile_native_support(profile_root);
            support && support->archive_migration && !profile_archive_migration_available()) {
            std::string error;
            if (!register_profile_archive_migration(profile_root, support->archive_migration, error)) {
                throw std::runtime_error(error);
            }
        }
        const auto propsets_module = fmt::format("{}.propsets", profile_root);
        auto* propsets = load_module(propsets_module);
        if (!propsets || propsets->errors() != 0) {
            throw std::runtime_error(fmt::format(
                "runtime: failed to load required propset module '{}'", propsets_module));
        }
        prime_propset_pools();

        register_package_data_specs();
        load_profile_hooks();
        if (!combat::initialize_policy(*this)) {
            throw std::runtime_error(
                "runtime: configured package combat policy does not implement the required contract");
        }

        if (time == nw::kernel::ServiceInitTime::kernel_start) {
            execute_profile_init();
        }

        const auto& init_mod = kernel::config().init_module();
        if (!init_mod.empty()) {
            auto* init = load_module(init_mod);
            if (!init || init->errors() != 0) {
                throw std::runtime_error(fmt::format(
                    "runtime: failed to load required init module '{}'", init_mod));
            }

            constexpr uint64_t init_module_gas_limit = 100'000'000;
            auto result = execute_script(init, "init", {}, init_module_gas_limit);
            if (!result.ok()) {
                throw std::runtime_error(fmt::format(
                    "runtime: profile init module '{}' failed: {}",
                    init_mod, result.error_message));
            }
        }
    } else if (time == kernel::ServiceInitTime::module_post_load
        && kernel::services().mode() == kernel::ServiceMode::game) {
        execute_profile_init();
    }
}

void Runtime::register_package_data_specs()
{
    namespace fs = std::filesystem;
    const auto& package_directory = select_package_directory(
        *kernel::config().profile());
    const auto spec_directory = package_directory / "data_specs";
    std::error_code error;
    if (!fs::is_directory(spec_directory, error) || error) {
        throw std::runtime_error(fmt::format(
            "runtime: package data-spec directory '{}' was not found",
            spec_directory.string()));
    }

    Vector<fs::path> paths;
    for (const auto& entry : fs::directory_iterator(spec_directory, error)) {
        if (error) { break; }
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            paths.push_back(entry.path());
        }
    }
    if (error) {
        throw std::runtime_error(fmt::format(
            "runtime: failed to enumerate package data specs '{}': {}",
            spec_directory.string(), error.message()));
    }
    std::ranges::sort(paths);

    for (const auto& path : paths) {
        Vector<DataSpec> specs;
        Vector<DataDiagnostic> diagnostics;
        if (!parse_data_specs(
                std::span<const fs::path>{&path, 1}, specs, diagnostics)) {
            const auto detail = diagnostics.empty()
                ? String{"unknown parse error"}
                : fmt::format("{}: {} (target '{}')",
                      diagnostics.front().source.string(),
                      diagnostics.front().message,
                      diagnostics.front().target);
            LOG_F(ERROR,
                "runtime: failed to parse structured data spec '{}'; disabling only that domain: {}",
                path.string(), detail);
            continue;
        }

        if (specs.size() != 1) {
            LOG_F(ERROR,
                "runtime: data spec '{}' produced {} domains; disabling that file",
                path.string(), specs.size());
            continue;
        }
        String diagnostic;
        if (!register_data_spec(std::move(specs.front()), diagnostic)) {
            LOG_F(ERROR,
                "runtime: failed to register data spec '{}'; disabling only that domain: {}",
                path.string(), diagnostic);
        }
    }
}

void Runtime::load_profile_hooks()
{
    const auto module_name = fmt::format(
        "{}.profile", *kernel::config().profile());
    auto* script = load_module(module_name);
    if (!script || script->errors() != 0) {
        throw std::runtime_error(fmt::format(
            "runtime: failed to load required package profile module '{}'",
            module_name));
    }

    auto* module = get_or_compile_module(script);
    if (!module) {
        throw std::runtime_error(fmt::format(
            "runtime: failed to compile required package profile module '{}'",
            module_name));
    }

    const auto* init = module->get_function("init");
    const auto* object_instantiated = module->get_function("object_instantiated");
    const auto* initialize_blueprints = module->get_function("initialize_blueprints");
    const auto* prepare_items = module->get_function("prepare_items");
    const auto* match_qualifier = module->get_function("match_qualifier");
    const std::array<TypeID, 1> object_parameters{object_type()};
    const auto object_array_type = type_id("array!(object)", false);
    const auto string_array_type = type_id("array!(string)", false);
    const auto int_array_type = type_id("array!(int)", false);
    const std::array<TypeID, 1> prepare_items_parameters{object_array_type};
    const std::array<TypeID, 6> blueprint_parameters{
        object_array_type, string_array_type, string_array_type,
        int_array_type, int_array_type, int_array_type};
    const std::array<TypeID, 5> qualifier_parameters{
        object_type(), int_type(), int_type(), int_type(), int_type()};
    if (!function_has_signature(*this, init,
            std::span<const TypeID>{}, bool_type())
        || !function_has_signature(*this, object_instantiated,
            object_parameters, void_type())
        || (initialize_blueprints
            && !function_has_signature(*this, initialize_blueprints,
                blueprint_parameters, bool_type()))
        || (prepare_items
            && !function_has_signature(*this, prepare_items,
                prepare_items_parameters, bool_type()))
        || !function_has_signature(*this, match_qualifier,
            qualifier_parameters, bool_type())) {
        throw std::runtime_error(fmt::format(
            "runtime: package profile module '{}' does not implement the required hook contract",
            module_name));
    }

    profile_hook_module_ = module;
    profile_init_hook_ = init;
    profile_object_instantiated_hook_ = object_instantiated;
    profile_initialize_blueprints_hook_ = initialize_blueprints;
    profile_prepare_items_hook_ = prepare_items;
    profile_match_qualifier_hook_ = match_qualifier;
    load_profile_display_hooks();
    load_profile_gameplay_hooks();
}

void Runtime::load_profile_display_hooks()
{
    constexpr std::array names{"project_item_displays", "project_marker_displays", "project_sound_displays", "project_creature_names", "project_object_animations"};
    constexpr std::array results{"array!(int)", "array!(core.display.MarkerDisplay)", "array!(core.display.SoundDisplay)", "array!(core.types.TextRef)", "array!(string)"};
    const std::array parameters{type_id("array!(object)", false), type_id("array!(bool)", false)};
    for (size_t i = 0; i < names.size(); ++i) {
        const auto* function = profile_hook_module_->get_function(names[i]);
        if (function && !function_has_signature(*this, function, std::span{parameters}.first(i == 3 ? 2 : 1), type_id(results[i], false))) {
            throw std::runtime_error(fmt::format("runtime: invalid selected-profile display hook '{}'", names[i]));
        }
        profile_display_hooks_[i] = function;
    }
    const auto* startup = profile_hook_module_->get_function("startup_models");
    if (startup && !function_has_signature(*this, startup, {}, type_id("array!(string)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile startup_models hook");
    }
    profile_startup_models_hook_ = startup;
    const auto* animations = profile_hook_module_->get_function("project_creature_animations");
    if (animations && !function_has_signature(*this, animations, {}, type_id("array!(core.display.CreatureAnimation)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_creature_animations hook");
    }
    load_profile_creature_animations(animations);
    const auto* previews = profile_hook_module_->get_function("preview_resources");
    if (previews && !function_has_signature(*this, previews, std::span{parameters}.first(1), type_id("array!(core.preview.Resources)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile preview_resources hook");
    }
    profile_preview_resources_hook_ = previews;
    const auto* creatures = profile_hook_module_->get_function("project_creature_models");
    const std::array creature_parameters{type_id("array!(int)", false), type_id("array!(int)", false)};
    if (creatures && !function_has_signature(*this, creatures, creature_parameters, type_id("array!(core.display.CreatureModelDisplay)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_creature_models hook");
    }
    profile_creature_models_hook_ = creatures;
    const auto integers = type_id("array!(int)", false);
    const auto booleans = type_id("array!(bool)", false);
    const std::array use_parameters{integers, integers, integers, integers, booleans, booleans};
    const auto* uses = profile_hook_module_->get_function("project_model_uses");
    if (uses && !function_has_signature(*this, uses, use_parameters, integers)) {
        throw std::runtime_error("runtime: invalid selected-profile project_model_uses hook");
    }
    profile_model_uses_hook_ = uses;
    const std::array helper_parameters{integers, booleans, booleans};
    const auto* helpers = profile_hook_module_->get_function("project_toolset_models");
    if (helpers && !function_has_signature(*this, helpers, helper_parameters, type_id("array!(core.display.ToolsetModelDisplay)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_toolset_models hook");
    }
    profile_toolset_models_hook_ = helpers;
    const std::array inspection_parameters{type_id("array!(object)", false), integers, integers};
    const auto* inspections = profile_hook_module_->get_function("project_object_inspections");
    if (inspections && !function_has_signature(*this, inspections, inspection_parameters, type_id("array!(core.inspection.View)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_object_inspections hook");
    }
    profile_object_inspections_hook_ = inspections;
    const std::array list_parameters{type_id("array!(object)", false), integers, integers, integers, integers};
    const auto* lists = profile_hook_module_->get_function("project_object_lists");
    if (lists && !function_has_signature(*this, lists, list_parameters, type_id("array!(core.object_list.Page)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_object_lists hook");
    }
    profile_object_lists_hook_ = lists;
    const auto* classes = profile_hook_module_->get_function("project_creature_classes");
    const std::array class_parameters{type_id("array!(object)", false)};
    if (classes && !function_has_signature(*this, classes, class_parameters, type_id("array!(core.creature_classes.State)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_creature_classes hook");
    }
    profile_creature_classes_hook_ = classes;
    const auto* class_rules = profile_hook_module_->get_function("class_rules");
    const std::array rule_parameters{integers};
    if (class_rules && !function_has_signature(*this, class_rules, rule_parameters, type_id("array!(core.creature_classes.Rule)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile class_rules hook");
    }
    profile_class_rules_hook_ = class_rules;
    const auto* replication = profile_hook_module_->get_function("replication_views");
    if (replication && !function_has_signature(*this, replication, {}, type_id("array!(core.replication.View)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile replication_views hook");
    }
    profile_replication_views_hook_ = replication;
    const auto* assignments = profile_hook_module_->get_function("propset_assignments");
    if (assignments && !function_has_signature(*this, assignments, {}, type_id("array!(core.replication.Assignment)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile propset_assignments hook");
    }
    profile_propset_assignments_hook_ = assignments;
    const auto* text_assignments = profile_hook_module_->get_function("text_assignments");
    if (text_assignments && !function_has_signature(*this, text_assignments, {}, type_id("array!(core.replication.TextAssignment)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile text_assignments hook");
    }
    profile_text_assignments_hook_ = text_assignments;
    const auto* tile_assignments = profile_hook_module_->get_function("tile_assignments");
    if (tile_assignments && !function_has_signature(*this, tile_assignments, {}, type_id("array!(core.replication.TileAssignment)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile tile_assignments hook");
    }
    profile_tile_assignments_hook_ = tile_assignments;
    const auto* validate_arrays = profile_hook_module_->get_function("validate_array_assignments");
    const auto string_arrays = type_id("array!(string)", false);
    const auto float_arrays = type_id("array!(float)", false);
    const auto bool_arrays = type_id("array!(bool)", false);
    const std::array array_parameters{type_id("array!(object)", false), string_arrays, string_arrays, integers, integers,
        integers, integers, float_arrays, float_arrays, bool_arrays, bool_arrays, string_arrays, string_arrays};
    if (validate_arrays && !function_has_signature(*this, validate_arrays, array_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_array_assignments hook");
    }
    profile_validate_array_assignments_hook_ = validate_arrays;
    const auto* validate_records = profile_hook_module_->get_function("validate_record_assignments");
    const std::array record_parameters{type_id("array!(object)", false), string_arrays, string_arrays, string_arrays,
        integers, integers, integers, integers, integers, float_arrays, float_arrays, bool_arrays, bool_arrays, string_arrays, string_arrays};
    if (validate_records && !function_has_signature(*this, validate_records, record_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_record_assignments hook");
    }
    profile_validate_record_assignments_hook_ = validate_records;
    const auto* validate_record_edits = profile_hook_module_->get_function("validate_record_edits");
    if (validate_record_edits && !function_has_signature(*this, validate_record_edits, record_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_record_edits hook");
    }
    profile_validate_record_edits_hook_ = validate_record_edits;
    const auto* validate_primitives = profile_hook_module_->get_function("validate_primitive_assignments");
    const std::array primitive_parameters{type_id("array!(object)", false), string_arrays, string_arrays,
        integers, integers, bool_arrays, integers, integers, integers, float_arrays, float_arrays, bool_arrays, bool_arrays};
    if (validate_primitives && !function_has_signature(*this, validate_primitives, primitive_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_primitive_assignments hook");
    }
    profile_validate_primitive_assignments_hook_ = validate_primitives;
    const auto* prepare_primitives = profile_hook_module_->get_function("prepare_primitive_assignments");
    if (prepare_primitives && !function_has_signature(*this, prepare_primitives, primitive_parameters, type_id("core.replication.PrimitivePreparation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile prepare_primitive_assignments hook");
    }
    profile_prepare_primitive_assignments_hook_ = prepare_primitives;

    const auto* validate_tiles = profile_hook_module_->get_function("validate_tile_rows");
    const std::array tile_parameters{type_id("array!(object)", false), integers, integers, integers, type_id("array!(object)", false)};
    if (validate_tiles && !function_has_signature(*this, validate_tiles, tile_parameters, type_id("core.replication.Validation", false))
        && !function_has_signature(*this, validate_tiles, std::span{tile_parameters}.first(4), type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_tile_rows hook");
    }
    profile_validate_tile_rows_hook_ = validate_tiles;
    const auto* insertions = profile_hook_module_->get_function("validate_area_insertions");
    const std::array insertion_parameters{object_type(), type_id("array!(object)", false), integers, integers};
    if (insertions && !function_has_signature(*this, insertions, insertion_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile validate_area_insertions hook");
    }
    profile_validate_area_insertions_hook_ = insertions;
    const auto* duplicates = profile_hook_module_->get_function("prepare_area_duplicates");
    const std::array duplicate_parameters{object_type(), type_id("array!(object)", false), type_id("array!(object)", false)};
    if (duplicates && !function_has_signature(*this, duplicates, duplicate_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile prepare_area_duplicates hook");
    }
    profile_prepare_area_duplicates_hook_ = duplicates;
    const auto* placements = profile_hook_module_->get_function("prepare_area_placements");
    const std::array placement_parameters{object_type(), type_id("array!(object)", false), type_id("array!(float)", false)};
    if (placements && !function_has_signature(*this, placements, placement_parameters, type_id("core.replication.Validation", false))) {
        throw std::runtime_error("runtime: invalid selected-profile prepare_area_placements hook");
    }
    profile_prepare_area_placements_hook_ = placements;
    const auto* text_reads = profile_hook_module_->get_function("text_read_intrinsics");
    if (text_reads && !function_has_signature(*this, text_reads, {}, integers)) {
        throw std::runtime_error("runtime: invalid selected-profile text_read_intrinsics hook");
    }
    compile_profile_text_sources(text_reads);
    const auto* catalogues = profile_hook_module_->get_function("rule_catalogues");
    if (catalogues && !function_has_signature(*this, catalogues, {}, type_id("array!(core.replication.Catalogue)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile rule_catalogues hook");
    }
    profile_rule_catalogues_hook_ = catalogues;
    const auto* records = profile_hook_module_->get_function("information_records");
    if (records && !function_has_signature(*this, records, {}, type_id("array!(core.replication.Records)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile information_records hook");
    }
    profile_record_views_hook_ = records;
    const auto* information = profile_hook_module_->get_function("project_information");
    const std::array information_parameters{type_id("array!(object)", false), type_id("array!(string)", false), integers, integers};
    if (information && !function_has_signature(*this, information, information_parameters, type_id("array!(core.inspection.View)", false))) {
        throw std::runtime_error("runtime: invalid selected-profile project_information hook");
    }
    profile_information_hook_ = information;
    compile_profile_resource_preparations();
}

void Runtime::load_profile_gameplay_hooks()
{
    profile_equip_item_hook_ = nullptr;
    profile_unequip_item_hook_ = nullptr;
    profile_can_equip_item_for_authoring_hook_ = nullptr;
    profile_publish_equipment_changes_hook_ = nullptr;
    profile_resolve_ability_policy_hook_ = nullptr;
    profile_begin_ability_hook_ = nullptr;
    profile_continue_ability_hook_ = nullptr;
    profile_complete_ability_hook_ = nullptr;
    profile_door_hook_type_hook_ = nullptr;
    profile_door_hook_type_for_appearance_hook_ = nullptr;
    profile_replace_sound_radius_hook_ = nullptr;
    profile_cursor_resource_hook_ = nullptr;
    profile_script_slots_.fill(ProfileScriptFieldBinding{});
    profile_enemy_faction_type_ = invalid_type_id;
    profile_enemy_faction_offset_ = UINT32_MAX;
    profile_door_state_propset_type_ = invalid_type_id;
    profile_door_open_state_offset_ = UINT32_MAX;
    profile_door_locked_offset_ = UINT32_MAX;
    profile_door_trapped_offset_ = UINT32_MAX;
    profile_door_linked_to_offset_ = UINT32_MAX;
    profile_door_linked_to_flags_offset_ = UINT32_MAX;
    profile_placeable_state_propset_type_ = invalid_type_id;
    profile_placeable_useable_offset_ = UINT32_MAX;
    profile_placeable_has_inventory_offset_ = UINT32_MAX;
    profile_placeable_static_offset_ = UINT32_MAX;
    profile_placeable_locked_offset_ = UINT32_MAX;
    profile_placeable_trapped_offset_ = UINT32_MAX;
    profile_trigger_state_propset_type_ = invalid_type_id;
    profile_trigger_type_offset_ = UINT32_MAX;
    profile_trigger_trapped_offset_ = UINT32_MAX;
    profile_trigger_linked_to_offset_ = UINT32_MAX;
    profile_trigger_linked_to_flags_offset_ = UINT32_MAX;

    if (!profile_hook_module_) {
        return;
    }

    const TypeID creature_type = object_subtype_for_tag(ObjectType::creature);
    const TypeID item_type = object_subtype_for_tag(ObjectType::item);
    const TypeID door_type_id = object_subtype_for_tag(ObjectType::door);
    const TypeID sound_type_id = object_subtype_for_tag(ObjectType::sound);
    const TypeID area_type = object_subtype_for_tag(ObjectType::area);

    const auto* resume = profile_hook_module_->get_function("should_resume_action");
    const std::array resume_params{creature_type, int_type(), object_type(), vec3_type(), int_type(), object_type()};
    if (resume && !function_has_signature(*this, resume, resume_params, bool_type())) {
        throw std::runtime_error("runtime: invalid selected-profile should_resume_action hook");
    }

    const auto* equip_hook = profile_hook_module_->get_function("equip_item");
    const std::array equip_params{creature_type, item_type, int_type()};
    if (equip_hook && !function_has_signature(*this, equip_hook, equip_params, bool_type())) {
        throw std::runtime_error("runtime: invalid selected-profile equip_item hook");
    }
    profile_equip_item_hook_ = equip_hook;

    const auto* unequip_hook = profile_hook_module_->get_function("unequip_item");
    const std::array unequip_params{creature_type, int_type()};
    if (unequip_hook && !function_has_signature(*this, unequip_hook, unequip_params, object_type())) {
        throw std::runtime_error("runtime: invalid selected-profile unequip_item hook");
    }
    profile_unequip_item_hook_ = unequip_hook;

    const auto* authoring_equip_hook = profile_hook_module_->get_function("can_equip_item_for_authoring");
    const std::array authoring_equip_params{item_type, int_type()};
    if (authoring_equip_hook
        && !function_has_signature(*this, authoring_equip_hook, authoring_equip_params, bool_type())) {
        throw std::runtime_error("runtime: invalid selected-profile can_equip_item_for_authoring hook");
    }
    profile_can_equip_item_for_authoring_hook_ = authoring_equip_hook;

    const auto* publish_equip = profile_hook_module_->get_function("publish_equipment_changes");
    if (publish_equip) {
        const TypeID changes_array_type = type_id("array!(core.item.EquipmentChange)", false);
        const std::array publish_params{creature_type, changes_array_type, bool_type()};
        if (changes_array_type == invalid_type_id
            || !function_has_signature(*this, publish_equip, publish_params, void_type())) {
            throw std::runtime_error("runtime: invalid selected-profile publish_equipment_changes hook");
        }
        profile_publish_equipment_changes_hook_ = publish_equip;
    }

    const auto* ability_policy = profile_hook_module_->get_function("resolve_ability_policy");
    if (ability_policy) {
        const TypeID policy_type = type_id("core.combat.AbilityPolicy", false);
        const std::array policy_params{creature_type, int_type(), int_type(), int_type(), int_type()};
        if (policy_type == invalid_type_id
            || !function_has_signature(*this, ability_policy, policy_params, policy_type)) {
            throw std::runtime_error("runtime: invalid selected-profile resolve_ability_policy hook");
        }
        profile_resolve_ability_policy_hook_ = ability_policy;
    }

    const auto* begin_hook = profile_hook_module_->get_function("begin_ability");
    if (begin_hook) {
        const TypeID begin_type = type_id("core.combat.AbilityBeginResult", false);
        const std::array begin_params{
            area_type, creature_type, int_type(), int_type(), int_type(), int_type(), int_type()};
        if (begin_type == invalid_type_id
            || !function_has_signature(*this, begin_hook, begin_params, begin_type)) {
            throw std::runtime_error("runtime: invalid selected-profile begin_ability hook");
        }
        profile_begin_ability_hook_ = begin_hook;
    }

    const auto* continue_hook = profile_hook_module_->get_function("continue_ability");
    const std::array continue_params{
        area_type, creature_type, int_type(), int_type(), int_type(), int_type(),
        int_type(), int_type(), int_type(), int_type(), int_type(), int_type()};
    if (continue_hook
        && !function_has_signature(*this, continue_hook, continue_params, bool_type())) {
        throw std::runtime_error("runtime: invalid selected-profile continue_ability hook");
    }
    profile_continue_ability_hook_ = continue_hook;

    const auto* complete_hook = profile_hook_module_->get_function("complete_ability");
    if (complete_hook) {
        const TypeID impact_type = type_id("core.combat.AbilityImpactResult", false);
        const std::array complete_params{
            area_type, creature_type, int_type(), int_type(), int_type(), int_type(),
            object_type(), bool_type(), float_type(), float_type(), float_type(),
            float_type(), int_type(), int_type(), int_type(), int_type(), int_type()};
        if (impact_type == invalid_type_id
            || !function_has_signature(*this, complete_hook, complete_params, impact_type)) {
            throw std::runtime_error("runtime: invalid selected-profile complete_ability hook");
        }
        profile_complete_ability_hook_ = complete_hook;
    }

    const auto* door_hook = profile_hook_module_->get_function("door_hook_type");
    const std::array door_hook_params{door_type_id};
    if (door_hook && !function_has_signature(*this, door_hook, door_hook_params, int_type())) {
        throw std::runtime_error("runtime: invalid selected-profile door_hook_type hook");
    }
    profile_door_hook_type_hook_ = door_hook;

    const auto* door_appearance_hook = profile_hook_module_->get_function("door_hook_type_for_appearance");
    const std::array door_appearance_params{int_type()};
    if (door_appearance_hook
        && !function_has_signature(*this, door_appearance_hook, door_appearance_params, int_type())) {
        throw std::runtime_error("runtime: invalid selected-profile door_hook_type_for_appearance hook");
    }
    profile_door_hook_type_for_appearance_hook_ = door_appearance_hook;

    const auto* sound_radius_hook = profile_hook_module_->get_function("replace_sound_radius");
    const std::array sound_radius_params{sound_type_id, float_type(), float_type()};
    if (sound_radius_hook
        && !function_has_signature(*this, sound_radius_hook, sound_radius_params, bool_type())) {
        throw std::runtime_error("runtime: invalid selected-profile replace_sound_radius hook");
    }
    profile_replace_sound_radius_hook_ = sound_radius_hook;

    const auto* cursor_hook = profile_hook_module_->get_function("cursor_resource");
    const std::array cursor_params{string_type()};
    if (cursor_hook && !function_has_signature(*this, cursor_hook, cursor_params, string_type())) {
        throw std::runtime_error("runtime: invalid selected-profile cursor_resource hook");
    }
    profile_cursor_resource_hook_ = cursor_hook;

    const TypeID resref_type = type_id("core.types.ResRef", false);
    const auto resolve_descriptor_propset = [&](StringView hook_name) -> TypeID {
        const auto* hook = profile_hook_module_->get_function(hook_name);
        if (!hook) {
            return invalid_type_id;
        }
        if (!function_has_signature(*this, hook, {}, string_type())) {
            throw std::runtime_error(fmt::format("runtime: invalid selected-profile {} hook", hook_name));
        }
        auto result = execute_compiled(profile_hook_module_, hook, {});
        if (!result.ok() || result.value.type_id != string_type() || result.value.storage != ValueStorage::heap) {
            throw std::runtime_error(fmt::format("runtime: selected-profile {} hook failed", hook_name));
        }
        const StringView schema_name = get_string_view(result.value.data.hptr);
        if (schema_name.empty()) {
            return invalid_type_id;
        }
        return type_id(schema_name, false);
    };

    const auto factions = resolve_descriptor_propset("enemy_faction_propset");
    if (factions != invalid_type_id) {
        if (const auto* def = get_struct_def(factions)) {
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const auto& field = def->fields[i];
                if (field.name.view() == "faction_id" && field.type_id == int_type()
                    && size_t(field.offset) + sizeof(int32_t) <= def->size) {
                    profile_enemy_faction_type_ = factions;
                    profile_enemy_faction_offset_ = field.offset;
                    break;
                }
            }
        }
    }
    const TypeID door_type = resolve_descriptor_propset("door_state_propset");
    if (door_type != invalid_type_id) {
        if (const auto* def = get_struct_def(door_type)) {
            profile_door_state_propset_type_ = door_type;
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const auto& f = def->fields[i];
                if (f.name.view() == "open_state"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_door_open_state_offset_ = f.offset;
                } else if (f.name.view() == "locked"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_door_locked_offset_ = f.offset;
                } else if (f.name.view() == "is_trapped"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_door_trapped_offset_ = f.offset;
                } else if (f.name.view() == "linked_to"
                    && f.type_id == string_type()
                    && static_cast<size_t>(f.offset) + sizeof(HeapPtr) <= def->size) {
                    profile_door_linked_to_offset_ = f.offset;
                } else if (f.name.view() == "linked_to_flags"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_door_linked_to_flags_offset_ = f.offset;
                }
            }
        }
    }

    const TypeID plc_type = resolve_descriptor_propset("placeable_scripts_propset");
    if (plc_type != invalid_type_id) {
        if (const auto* def = get_struct_def(plc_type)) {
            profile_placeable_state_propset_type_ = plc_type;
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const auto& f = def->fields[i];
                if (f.type_id != int_type()
                    || static_cast<size_t>(f.offset) + sizeof(int32_t) > def->size) {
                    continue;
                }
                if (f.name.view() == "useable") {
                    profile_placeable_useable_offset_ = f.offset;
                } else if (f.name.view() == "has_inventory") {
                    profile_placeable_has_inventory_offset_ = f.offset;
                } else if (f.name.view() == "static") {
                    profile_placeable_static_offset_ = f.offset;
                } else if (f.name.view() == "locked") {
                    profile_placeable_locked_offset_ = f.offset;
                } else if (f.name.view() == "is_trapped") {
                    profile_placeable_trapped_offset_ = f.offset;
                }
            }
        }
    }

    const TypeID trig_type = resolve_descriptor_propset("trigger_scripts_propset");
    if (trig_type != invalid_type_id) {
        if (const auto* def = get_struct_def(trig_type)) {
            profile_trigger_state_propset_type_ = trig_type;
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const auto& f = def->fields[i];
                if (f.name.view() == "trigger_type"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_trigger_type_offset_ = f.offset;
                } else if (f.name.view() == "is_trapped"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_trigger_trapped_offset_ = f.offset;
                } else if (f.name.view() == "linked_to"
                    && f.type_id == string_type()
                    && static_cast<size_t>(f.offset) + sizeof(HeapPtr) <= def->size) {
                    profile_trigger_linked_to_offset_ = f.offset;
                } else if (f.name.view() == "linked_to_flags"
                    && f.type_id == int_type()
                    && static_cast<size_t>(f.offset) + sizeof(int32_t) <= def->size) {
                    profile_trigger_linked_to_flags_offset_ = f.offset;
                }
            }
        }
    }

    if (resref_type != invalid_type_id) {
        auto bind_resref_fields = [&](TypeID propset_type,
                                      std::initializer_list<std::pair<StringView, ObjectScriptSlot>> mapping) {
            if (propset_type == invalid_type_id) {
                return;
            }
            const auto* def = get_struct_def(propset_type);
            if (!def) {
                return;
            }
            for (uint32_t i = 0; i < def->field_count; ++i) {
                const auto& f = def->fields[i];
                if (f.type_id != resref_type
                    || static_cast<size_t>(f.offset) + sizeof(Resref) > def->size) {
                    continue;
                }
                const StringView fname = f.name.view();
                for (const auto& [expected, slot] : mapping) {
                    if (fname == expected) {
                        profile_script_slots_[static_cast<size_t>(slot)] = ProfileScriptFieldBinding{
                            .propset_type = propset_type,
                            .field_offset = f.offset,
                        };
                    }
                }
            }
        };

        TypeID cre_scripts_type = resolve_descriptor_propset("creature_scripts_propset");
        if (cre_scripts_type == invalid_type_id) {
            cre_scripts_type = resolve_descriptor_propset("creature_heartbeat_propset");
        }
        bind_resref_fields(cre_scripts_type, {
                                                 {"on_spawn", ObjectScriptSlot::creature_on_spawn},
                                                 {"on_death", ObjectScriptSlot::creature_on_death},
                                                 {"on_attacked", ObjectScriptSlot::creature_on_attacked},
                                                 {"on_damaged", ObjectScriptSlot::creature_on_damaged},
                                                 {"on_conversation", ObjectScriptSlot::creature_on_conversation},
                                                 {"on_heartbeat", ObjectScriptSlot::creature_on_heartbeat},
                                                 {"on_user_defined", ObjectScriptSlot::creature_on_user_defined},
                                                 {"conversation", ObjectScriptSlot::creature_conversation},
                                             });

        TypeID door_scripts_type = resolve_descriptor_propset("door_scripts_propset");
        if (door_scripts_type == invalid_type_id) {
            door_scripts_type = door_type;
        }
        bind_resref_fields(door_scripts_type, {
                                                  {"on_open", ObjectScriptSlot::door_on_open},
                                                  {"on_closed", ObjectScriptSlot::door_on_closed},
                                                  {"on_damaged", ObjectScriptSlot::door_on_damaged},
                                                  {"on_death", ObjectScriptSlot::door_on_death},
                                                  {"on_click", ObjectScriptSlot::door_on_click},
                                                  {"on_heartbeat", ObjectScriptSlot::door_on_heartbeat},
                                                  {"on_user_defined", ObjectScriptSlot::door_on_user_defined},
                                                  {"conversation", ObjectScriptSlot::door_conversation},
                                              });

        const TypeID plc_scripts_type = resolve_descriptor_propset("placeable_scripts_propset");
        bind_resref_fields(plc_scripts_type, {
                                                 {"on_used", ObjectScriptSlot::placeable_on_used},
                                                 {"on_open", ObjectScriptSlot::placeable_on_open},
                                                 {"on_closed", ObjectScriptSlot::placeable_on_closed},
                                                 {"on_inventory_disturbed", ObjectScriptSlot::placeable_on_inventory_disturbed},
                                                 {"on_damaged", ObjectScriptSlot::placeable_on_damaged},
                                                 {"on_death", ObjectScriptSlot::placeable_on_death},
                                                 {"on_heartbeat", ObjectScriptSlot::placeable_on_heartbeat},
                                                 {"on_user_defined", ObjectScriptSlot::placeable_on_user_defined},
                                                 {"conversation", ObjectScriptSlot::placeable_conversation},
                                             });

        const TypeID trig_scripts_type = resolve_descriptor_propset("trigger_scripts_propset");
        bind_resref_fields(trig_scripts_type, {
                                                  {"on_enter", ObjectScriptSlot::trigger_on_enter},
                                                  {"on_exit", ObjectScriptSlot::trigger_on_exit},
                                                  {"on_heartbeat", ObjectScriptSlot::trigger_on_heartbeat},
                                                  {"on_user_defined", ObjectScriptSlot::trigger_on_user_defined},
                                              });
    }
}

bool Runtime::profile_displays_available() const noexcept
{
    return std::ranges::all_of(std::span{profile_display_hooks_}.first(4), [](const auto* hook) { return hook != nullptr; });
}

bool Runtime::profile_inspections_available() const noexcept
{
    return profile_object_inspections_hook_ != nullptr;
}

bool Runtime::profile_lists_available() const noexcept
{
    return profile_object_lists_hook_ != nullptr;
}

bool Runtime::profile_information_available() const noexcept
{
    return profile_information_hook_ != nullptr;
}

bool Runtime::profile_classes_available() const noexcept
{
    return profile_creature_classes_hook_ != nullptr;
}

void Runtime::execute_profile_init()
{
    if (!profile_hook_module_ || !profile_init_hook_) {
        throw std::runtime_error(
            "runtime: selected package profile hooks are not loaded");
    }
    constexpr uint64_t profile_init_gas_limit = 100'000'000;
    auto result = execute_compiled(profile_hook_module_, profile_init_hook_, {},
        profile_init_gas_limit);
    if (!result.ok()) {
        throw std::runtime_error(fmt::format(
            "runtime: selected package profile initialization failed: {}",
            result.error_message));
    }
    if (result.value.type_id != bool_type()) {
        throw std::runtime_error(
            "runtime: selected package profile initialization returned an invalid result");
    }
    if (!result.value.data.bval) {
        LOG_F(WARNING,
            "runtime: selected package profile initialized with degraded data domains");
    }
}

bool Runtime::profile_object_instantiated(ObjectHandle object)
{
    if (!profile_hook_module_ || !profile_object_instantiated_hook_) {
        LOG_F(ERROR,
            "runtime: selected package object-instantiated hook is unavailable");
        return false;
    }
    Value object_value{object_type()};
    object_value.data.oval = object;
    constexpr uint64_t object_hook_gas_limit = 10'000'000;
    auto result = execute_compiled(profile_hook_module_,
        profile_object_instantiated_hook_, {object_value}, object_hook_gas_limit);
    if (!result.ok()) {
        LOG_F(WARNING,
            "runtime: selected package object-instantiated hook failed for 0x{:016x}: {}",
            object.to_ull(), result.error_message);
    }
    return result.ok();
}

bool Runtime::profile_initialize_blueprints(
    std::span<const ProfileBlueprintInitialization> rows,
    String& diagnostic)
{
    diagnostic.clear();
    if (!profile_hook_module_ || !profile_initialize_blueprints_hook_) {
        diagnostic = "selected package does not provide blueprint initialization";
        return false;
    }

    const auto object_array_type = type_id("array!(object)", false);
    const auto string_array_type = type_id("array!(string)", false);
    const auto int_array_type = type_id("array!(int)", false);
    if (object_array_type == invalid_type_id
        || string_array_type == invalid_type_id
        || int_array_type == invalid_type_id) {
        diagnostic = "blueprint initializer array types are unavailable";
        return false;
    }

    ScopedRoots roots{*this, 6};
    const auto make_object_array = [&]() -> Value {
        const auto pointer = create_array_typed(object_type(), rows.size());
        auto* array = get_array_typed(pointer);
        if (!array) { return {}; }
        for (const auto& row : rows) {
            array->append_value(Value::make_object(row.object), *this);
        }
        return Value::make_heap(pointer, object_array_type);
    };
    const auto make_int_array = [&](int32_t ProfileBlueprintInitialization::* member) -> Value {
        const auto pointer = create_array_typed(int_type(), rows.size());
        auto* array = get_array_typed(pointer);
        if (!array) { return {}; }
        for (const auto& row : rows) {
            array->append_value(Value::make_int(row.*member), *this);
        }
        return Value::make_heap(pointer, int_array_type);
    };
    const auto make_string_array = [&](std::string_view ProfileBlueprintInitialization::* member) -> Value {
        const auto pointer = create_array_typed(string_type(), rows.size());
        auto* array = get_array_typed(pointer);
        if (!array) { return {}; }
        for (const auto& row : rows) {
            array->append_value(
                Value::make_string(alloc_string(row.*member)), *this);
        }
        return Value::make_heap(pointer, string_array_type);
    };

    const Value object_values = make_object_array();
    if (object_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint object input";
        return false;
    }
    roots.add(object_values);
    const Value name_values = make_string_array(
        &ProfileBlueprintInitialization::name);
    if (name_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint name input";
        return false;
    }
    roots.add(name_values);
    const Value last_name_values = make_string_array(
        &ProfileBlueprintInitialization::last_name);
    if (last_name_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint last-name input";
        return false;
    }
    roots.add(last_name_values);
    const Value race_values = make_int_array(&ProfileBlueprintInitialization::race);
    if (race_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint race input";
        return false;
    }
    roots.add(race_values);
    const Value class_values = make_int_array(&ProfileBlueprintInitialization::class_id);
    if (class_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint class input";
        return false;
    }
    roots.add(class_values);
    const Value base_item_values = make_int_array(&ProfileBlueprintInitialization::base_item);
    if (base_item_values.type_id == invalid_type_id) {
        diagnostic = "could not allocate blueprint base-item input";
        return false;
    }
    roots.add(base_item_values);

    Vector<Value> arguments;
    arguments.reserve(6);
    arguments.push_back(object_values);
    arguments.push_back(name_values);
    arguments.push_back(last_name_values);
    arguments.push_back(race_values);
    arguments.push_back(class_values);
    arguments.push_back(base_item_values);
    constexpr uint64_t blueprint_hook_gas_limit = 10'000'000;
    auto result = execute_compiled(profile_hook_module_,
        profile_initialize_blueprints_hook_, arguments,
        blueprint_hook_gas_limit);
    if (!result.ok()) {
        diagnostic = result.error_message;
        return false;
    }
    if (result.value.type_id != bool_type() || !result.value.data.bval) {
        diagnostic = "selected package rejected blueprint initialization";
        return false;
    }
    return true;
}

bool Runtime::profile_prepare_items(
    std::span<const ObjectHandle> items,
    String& diagnostic)
{
    diagnostic.clear();
    if (items.empty() || !profile_hook_module_ || !profile_prepare_items_hook_) {
        return true;
    }

    for (const auto handle : items) {
        if (handle.id == object_invalid || handle.type != ObjectType::item) {
            diagnostic = "item native preparation requires valid item handles";
            return false;
        }
    }

    const auto object_array_type = type_id("array!(object)", false);
    if (object_array_type == invalid_type_id) {
        diagnostic = "item preparation array type is unavailable";
        return false;
    }

    for (const auto handle : items) {
        init_object_propsets(handle);
    }

    const HeapPtr array_ptr = create_array_typed(object_type(), items.size());
    auto* array = get_array_typed(array_ptr);
    if (!array) {
        diagnostic = "could not allocate item preparation input";
        return false;
    }
    const Value array_val = Value::make_heap(array_ptr, object_array_type);
    ScopedRoots roots{*this, 1};
    roots.add(array_val);
    for (const auto handle : items) {
        array->append_value(Value::make_object(handle), *this);
    }

    constexpr uint64_t prepare_items_gas_limit = 10'000'000;
    auto result = execute_compiled(profile_hook_module_,
        profile_prepare_items_hook_, {array_val}, prepare_items_gas_limit);
    if (!result.ok()) {
        diagnostic = result.error_message;
        return false;
    }
    if (result.value.type_id != bool_type() || !result.value.data.bval) {
        diagnostic = "selected package rejected item preparation";
        return false;
    }
    return true;
}

bool Runtime::profile_match_qualifier(ObjectHandle object, int32_t type,
    int32_t subtype, int32_t match, int32_t value)
{
    if (!profile_hook_module_ || !profile_match_qualifier_hook_) {
        LOG_F(ERROR, "runtime: selected package qualifier hook is unavailable");
        return false;
    }
    Value object_value{object_type()};
    object_value.data.oval = object;
    auto result = execute_compiled(profile_hook_module_,
        profile_match_qualifier_hook_,
        {object_value, Value::make_int(type), Value::make_int(subtype),
            Value::make_int(match), Value::make_int(value)});
    if (!result.ok() || result.value.type_id != bool_type()) {
        LOG_F(ERROR,
            "runtime: selected package qualifier hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    return result.value.data.bval;
}

StringView Runtime::profile_module_for_hook(StringView function) const
{
    if (!profile_hook_module_ || !profile_hook_module_->get_function(function)) { return {}; }
    return profile_hook_module_->module_name;
}

bool Runtime::profile_has_equipment_hooks() const noexcept
{
    return profile_hook_module_ != nullptr
        && profile_equip_item_hook_ != nullptr
        && profile_unequip_item_hook_ != nullptr;
}

bool Runtime::profile_equip_item(ObjectHandle creature, ObjectHandle item, int32_t slot, bool& out_applied)
{
    out_applied = false;
    if (!profile_hook_module_ || !profile_equip_item_hook_) {
        return false;
    }
    Value cre_val = Value::make_object(creature);
    cre_val.type_id = object_subtype_for_tag(creature.type);
    Value item_val = Value::make_object(item);
    item_val.type_id = object_subtype_for_tag(item.type);
    auto result = execute_compiled(profile_hook_module_, profile_equip_item_hook_,
        {cre_val, item_val, Value::make_int(slot)});
    if (!result.ok() || result.value.type_id != bool_type()) {
        LOG_F(WARNING, "runtime: selected-profile equip_item hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    out_applied = result.value.data.bval;
    return true;
}

bool Runtime::profile_unequip_item(ObjectHandle creature, int32_t slot, ObjectHandle& out_removed)
{
    out_removed = ObjectHandle{};
    if (!profile_hook_module_ || !profile_unequip_item_hook_) {
        return false;
    }
    Value cre_val = Value::make_object(creature);
    cre_val.type_id = object_subtype_for_tag(creature.type);
    auto result = execute_compiled(profile_hook_module_, profile_unequip_item_hook_,
        {cre_val, Value::make_int(slot)});
    if (!result.ok() || !is_object_like_type(result.value.type_id)) {
        LOG_F(WARNING, "runtime: selected-profile unequip_item hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    out_removed = result.value.data.oval;
    return true;
}

bool Runtime::profile_can_equip_items_for_authoring(std::span<const ObjectHandle> items,
    std::span<const int32_t> slots, std::span<uint8_t> out_allowed)
{
    if (items.size() != slots.size() || items.size() != out_allowed.size()) {
        return false;
    }
    if (!profile_hook_module_ || !profile_can_equip_item_for_authoring_hook_) {
        std::fill(out_allowed.begin(), out_allowed.end(), uint8_t{1});
        return true;
    }
    std::fill(out_allowed.begin(), out_allowed.end(), uint8_t{0});
    for (size_t i = 0; i < items.size(); ++i) {
        Value item_val = Value::make_object(items[i]);
        item_val.type_id = object_subtype_for_tag(items[i].type);
        auto result = execute_compiled(profile_hook_module_,
            profile_can_equip_item_for_authoring_hook_,
            {item_val, Value::make_int(slots[i])});
        if (result.ok() && result.value.type_id == bool_type() && result.value.data.bval) {
            out_allowed[i] = 1;
        }
    }
    return true;
}

bool Runtime::profile_publish_equipment_changes(ObjectHandle creature,
    std::span<const EquipmentChange> changes, bool reverse, std::string* out_error)
{
    if (out_error) {
        out_error->clear();
    }
    if (changes.empty()) {
        return true;
    }
    if (!profile_hook_module_ || !profile_publish_equipment_changes_hook_) {
        return true;
    }
    const TypeID type = type_id("core.item.EquipmentChange", false);
    if (type == invalid_type_id) {
        if (out_error) {
            *out_error = "Equipment policy publication missing core.item.EquipmentChange type";
        }
        return false;
    }
    const HeapPtr array_ptr = create_array_typed(type, changes.size());
    auto* array = get_array_typed(array_ptr);
    if (!array) {
        if (out_error) {
            *out_error = "Equipment policy publication failed to allocate EquipmentChange array";
        }
        return false;
    }
    const Value value = Value::make_heap(array_ptr, heap_.get_header(array_ptr)->type_id);
    ScopedRoots roots{*this, 1};
    roots.add(value);
    for (auto change : changes) {
        if (reverse) {
            std::swap(change.before, change.after);
        }
        array->append_value(detail::make_value(this, change), *this);
    }
    Value cre_val = Value::make_object(creature);
    cre_val.type_id = object_subtype_for_tag(creature.type);
    auto result = execute_compiled(profile_hook_module_, profile_publish_equipment_changes_hook_,
        {cre_val, value, Value::make_bool(true)});
    if (!result.ok()) {
        LOG_F(WARNING, "runtime: selected-profile publish_equipment_changes hook failed: {}",
            result.error_message);
        if (out_error) {
            *out_error = "Equipment policy publication script failed";
            if (!result.error_message.empty()) {
                *out_error += ": ";
                *out_error += result.error_message;
            }
        }
        return false;
    }
    return true;
}

bool Runtime::profile_has_ability_policy_hook() const noexcept
{
    return profile_hook_module_ != nullptr && profile_resolve_ability_policy_hook_ != nullptr;
}

bool Runtime::profile_resolve_ability_policy(ObjectHandle caster, int32_t domain, int32_t ability,
    int32_t source, int32_t modifier, ProfileAbilityPolicy& out_policy)
{
    out_policy = {};
    if (!profile_hook_module_ || !profile_resolve_ability_policy_hook_) {
        return false;
    }
    Value caster_val = Value::make_object(caster);
    caster_val.type_id = object_subtype_for_tag(caster.type);
    auto result = execute_compiled(profile_hook_module_, profile_resolve_ability_policy_hook_,
        {caster_val, Value::make_int(domain), Value::make_int(ability),
            Value::make_int(source), Value::make_int(modifier)});
    if (!result.ok() || result.value.type_id != profile_resolve_ability_policy_hook_->return_type) {
        LOG_F(WARNING, "runtime: selected-profile resolve_ability_policy hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    const auto* def = get_struct_def(result.value.type_id);
    if (!def || def->field_count < 4) {
        return false;
    }
    const float range = read_struct_value_field(result.value, def, 0).data.fval;
    const float aoe_radius = read_struct_value_field(result.value, def, 1).data.fval;
    const int32_t cast_ticks = read_struct_value_field(result.value, def, 2).data.ival;
    const bool valid = read_struct_value_field(result.value, def, 3).data.bval;
    if (!std::isfinite(range) || range < 0.0f || !std::isfinite(aoe_radius) || aoe_radius < 0.0f
        || cast_ticks < 0) {
        return false;
    }
    out_policy.range = range;
    out_policy.aoe_radius = aoe_radius;
    out_policy.cast_ticks = static_cast<uint32_t>(cast_ticks);
    out_policy.valid = valid;
    return true;
}

bool Runtime::profile_begin_ability(ObjectHandle area, ObjectHandle actor, int32_t domain,
    int32_t ability, int32_t source, int32_t modifier, uint8_t flags,
    ProfileAbilityBeginResult& out_begin)
{
    out_begin = {};
    if (!profile_hook_module_ || !profile_begin_ability_hook_) {
        return false;
    }
    Value area_val = Value::make_object(area);
    area_val.type_id = object_subtype_for_tag(area.type);
    Value actor_val = Value::make_object(actor);
    actor_val.type_id = object_subtype_for_tag(actor.type);
    auto result = execute_compiled(profile_hook_module_, profile_begin_ability_hook_,
        {area_val, actor_val, Value::make_int(domain), Value::make_int(ability),
            Value::make_int(source), Value::make_int(modifier),
            Value::make_int(static_cast<int32_t>(flags))});
    if (!result.ok() || result.value.type_id != profile_begin_ability_hook_->return_type) {
        LOG_F(WARNING, "runtime: selected-profile begin_ability hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    const auto* def = get_struct_def(result.value.type_id);
    if (!def || def->field_count < 5) {
        return false;
    }
    out_begin.status = read_struct_value_field(result.value, def, 0).data.ival;
    out_begin.context[0] = read_struct_value_field(result.value, def, 1).data.ival;
    out_begin.context[1] = read_struct_value_field(result.value, def, 2).data.ival;
    out_begin.context[2] = read_struct_value_field(result.value, def, 3).data.ival;
    out_begin.context[3] = read_struct_value_field(result.value, def, 4).data.ival;
    return true;
}

bool Runtime::profile_has_continue_ability_hook() const noexcept
{
    return profile_hook_module_ && profile_continue_ability_hook_;
}

std::optional<bool> Runtime::profile_continue_ability(ObjectHandle area, ObjectHandle actor,
    int32_t domain, int32_t ability, int32_t source, int32_t modifier, uint8_t flags,
    int32_t damage_taken, std::span<const int32_t, 4> context)
{
    if (!profile_hook_module_ || !profile_continue_ability_hook_) {
        return std::nullopt;
    }
    Value area_val = Value::make_object(area);
    area_val.type_id = object_subtype_for_tag(area.type);
    Value actor_val = Value::make_object(actor);
    actor_val.type_id = object_subtype_for_tag(actor.type);
    Vector<Value> args;
    args.reserve(12);
    args.push_back(area_val);
    args.push_back(actor_val);
    args.push_back(Value::make_int(domain));
    args.push_back(Value::make_int(ability));
    args.push_back(Value::make_int(source));
    args.push_back(Value::make_int(modifier));
    args.push_back(Value::make_int(static_cast<int32_t>(flags)));
    args.push_back(Value::make_int(damage_taken));
    args.push_back(Value::make_int(context[0]));
    args.push_back(Value::make_int(context[1]));
    args.push_back(Value::make_int(context[2]));
    args.push_back(Value::make_int(context[3]));
    auto result = execute_compiled(profile_hook_module_, profile_continue_ability_hook_, args);
    if (!result.ok() || result.value.type_id != bool_type()) {
        LOG_F(WARNING, "runtime: selected-profile continue_ability hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return std::nullopt;
    }
    return result.value.data.bval;
}

bool Runtime::profile_complete_ability(ObjectHandle area, ObjectHandle actor,
    int32_t domain, int32_t ability, int32_t source, int32_t modifier,
    ObjectHandle target, bool has_point, glm::vec3 point, float aoe_radius,
    uint8_t flags, std::span<const int32_t, 4> context,
    ProfileAbilityImpactResult& out_result)
{
    out_result = {};
    if (!profile_hook_module_ || !profile_complete_ability_hook_) {
        return false;
    }
    Value area_val = Value::make_object(area);
    area_val.type_id = object_subtype_for_tag(area.type);
    Value actor_val = Value::make_object(actor);
    actor_val.type_id = object_subtype_for_tag(actor.type);
    Vector<Value> args;
    args.reserve(17);
    args.push_back(area_val);
    args.push_back(actor_val);
    args.push_back(Value::make_int(domain));
    args.push_back(Value::make_int(ability));
    args.push_back(Value::make_int(source));
    args.push_back(Value::make_int(modifier));
    args.push_back(Value::make_object(target));
    args.push_back(Value::make_bool(has_point));
    args.push_back(Value::make_float(point.x));
    args.push_back(Value::make_float(point.y));
    args.push_back(Value::make_float(point.z));
    args.push_back(Value::make_float(aoe_radius));
    args.push_back(Value::make_int(static_cast<int32_t>(flags)));
    args.push_back(Value::make_int(context[0]));
    args.push_back(Value::make_int(context[1]));
    args.push_back(Value::make_int(context[2]));
    args.push_back(Value::make_int(context[3]));

    auto result = execute_compiled(profile_hook_module_, profile_complete_ability_hook_, args);
    if (!result.ok() || result.value.type_id != profile_complete_ability_hook_->return_type) {
        LOG_F(WARNING, "runtime: selected-profile complete_ability hook failed: {}",
            result.ok() ? "invalid return type" : result.error_message);
        return false;
    }
    const auto* def = get_struct_def(result.value.type_id);
    if (!def || def->field_count < 3) {
        return false;
    }
    out_result.status = read_struct_value_field(result.value, def, 0).data.ival;
    const int32_t applied = read_struct_value_field(result.value, def, 1).data.ival;
    const int32_t affected = read_struct_value_field(result.value, def, 2).data.ival;
    out_result.applied_effects = applied > 0 ? static_cast<uint32_t>(applied) : 0u;
    out_result.affected_count = affected > 0 ? static_cast<uint32_t>(affected) : 0u;
    return true;
}

bool Runtime::profile_object_scripts(ObjectScriptSlot slot,
    std::span<const ObjectHandle> objects,
    std::span<Resref> out_scripts)
{
    if (objects.size() != out_scripts.size()
        || static_cast<size_t>(slot) >= profile_script_slots_.size()) {
        return false;
    }
    std::fill(out_scripts.begin(), out_scripts.end(), Resref{});
    const auto& binding = profile_script_slots_[static_cast<size_t>(slot)];
    if (binding.propset_type == invalid_type_id || binding.field_offset == UINT32_MAX) {
        return true;
    }
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto ref = find_propset_ref(binding.propset_type, objects[i]);
        if (ref.storage != ValueStorage::propset || !ref.data.propset_ptr) {
            continue;
        }
        const auto* hdr = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
        if (!hdr->alive()) {
            continue;
        }
        const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
        std::memcpy(&out_scripts[i], base + binding.field_offset, sizeof(Resref));
    }
    return true;
}

bool Runtime::profile_creature_heartbeats(std::span<const ObjectHandle> actors,
    std::span<Resref> out_scripts)
{
    return profile_object_scripts(ObjectScriptSlot::creature_on_heartbeat, actors, out_scripts);
}

bool Runtime::profile_trigger_scripts(std::span<const ObjectHandle> triggers,
    std::span<Resref> out_on_enter,
    std::span<Resref> out_on_exit,
    std::span<Resref> out_on_heartbeat)
{
    if (triggers.size() != out_on_enter.size()
        || triggers.size() != out_on_exit.size()
        || triggers.size() != out_on_heartbeat.size()) {
        return false;
    }
    return profile_object_scripts(ObjectScriptSlot::trigger_on_enter, triggers, out_on_enter)
        && profile_object_scripts(ObjectScriptSlot::trigger_on_exit, triggers, out_on_exit)
        && profile_object_scripts(ObjectScriptSlot::trigger_on_heartbeat, triggers, out_on_heartbeat);
}

StringView Runtime::get_script_param(StringView key) const noexcept
{
    if (key.empty() || active_script_params_.empty()) {
        return {};
    }
    for (const auto& [k, v] : active_script_params_) {
        if (StringView{k} == key) {
            return StringView{v};
        }
    }
    return {};
}

void Runtime::profile_enemy_factions(std::span<const ObjectHandle> actors, std::span<int32_t> out)
{
    std::ranges::fill(out, -1);
    if (actors.size() != out.size() || profile_enemy_faction_type_ == invalid_type_id) { return; }
    for (size_t i = 0; i < actors.size(); ++i) {
        const auto ref = find_propset_ref(profile_enemy_faction_type_, actors[i]);
        if (ref.storage != ValueStorage::propset || !ref.data.propset_ptr
            || !reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr)->alive()) { continue; }
        const auto* data = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
        int32_t id = -1;
        std::memcpy(&id, data + profile_enemy_faction_offset_, sizeof(id));
        if (id >= 0 && id <= UINT16_MAX) { out[i] = id; }
    }
}

bool Runtime::profile_door_open_states(std::span<const ObjectHandle> doors,
    std::span<int32_t> out_states)
{
    if (doors.size() != out_states.size()) {
        return false;
    }
    std::fill(out_states.begin(), out_states.end(), -1);
    if (profile_door_state_propset_type_ == invalid_type_id
        || profile_door_open_state_offset_ == UINT32_MAX) {
        return true;
    }
    for (size_t i = 0; i < doors.size(); ++i) {
        const auto ref = find_propset_ref(profile_door_state_propset_type_, doors[i]);
        if (ref.storage != ValueStorage::propset || !ref.data.propset_ptr) {
            continue;
        }
        const auto* hdr = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
        if (!hdr->alive()) {
            continue;
        }
        const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
        int32_t state = -1;
        std::memcpy(&state, base + profile_door_open_state_offset_, sizeof(int32_t));
        if (state >= 0 && state <= 2) {
            out_states[i] = state;
        }
    }
    return true;
}

bool Runtime::profile_object_interaction_flags(std::span<const ObjectHandle> objects,
    std::span<uint8_t> out_flags)
{
    if (objects.size() != out_flags.size()) {
        return false;
    }
    std::fill(out_flags.begin(), out_flags.end(), uint8_t{0});
    auto read_i32 = [](const uint8_t* base, uint32_t offset) noexcept -> int32_t {
        int32_t v = 0;
        std::memcpy(&v, base + offset, sizeof(int32_t));
        return v;
    };
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto handle = objects[i];
        if (handle.id == object_invalid) { continue; }
        switch (handle.type) {
        case ObjectType::door: {
            uint8_t flags = object_interact_usable;
            if (profile_door_state_propset_type_ != invalid_type_id) {
                const auto ref = find_propset_ref(profile_door_state_propset_type_, handle);
                if (ref.storage == ValueStorage::propset && ref.data.propset_ptr) {
                    const auto* hdr = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
                    if (hdr->alive()) {
                        const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
                        if (profile_door_locked_offset_ != UINT32_MAX
                            && read_i32(base, profile_door_locked_offset_) != 0) {
                            flags |= object_interact_locked;
                        }
                        if (profile_door_trapped_offset_ != UINT32_MAX
                            && read_i32(base, profile_door_trapped_offset_) != 0) {
                            flags |= object_interact_trapped;
                        }
                        const bool has_link_flags = profile_door_linked_to_flags_offset_ != UINT32_MAX
                            && read_i32(base, profile_door_linked_to_flags_offset_) != 0;
                        bool has_link_target = false;
                        if (has_link_flags && profile_door_linked_to_offset_ != UINT32_MAX) {
                            HeapPtr str_ptr{};
                            std::memcpy(&str_ptr, base + profile_door_linked_to_offset_, sizeof(HeapPtr));
                            if (str_ptr.value != 0 && !get_string_view(str_ptr).empty()) {
                                has_link_target = true;
                            }
                        }
                        if (has_link_flags && has_link_target) {
                            flags |= object_interact_transition;
                        }
                    }
                }
            }
            out_flags[i] = flags;
            break;
        }
        case ObjectType::placeable: {
            uint8_t flags = 0;
            if (profile_placeable_state_propset_type_ != invalid_type_id) {
                const auto ref = find_propset_ref(profile_placeable_state_propset_type_, handle);
                if (ref.storage == ValueStorage::propset && ref.data.propset_ptr) {
                    const auto* hdr = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
                    if (hdr->alive()) {
                        const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
                        const bool is_static = profile_placeable_static_offset_ != UINT32_MAX
                            && read_i32(base, profile_placeable_static_offset_) != 0;
                        const bool useable = !is_static
                            && profile_placeable_useable_offset_ != UINT32_MAX
                            && read_i32(base, profile_placeable_useable_offset_) != 0;
                        const bool has_inv = !is_static
                            && profile_placeable_has_inventory_offset_ != UINT32_MAX
                            && read_i32(base, profile_placeable_has_inventory_offset_) != 0;
                        const bool locked = !is_static
                            && profile_placeable_locked_offset_ != UINT32_MAX
                            && read_i32(base, profile_placeable_locked_offset_) != 0;
                        const bool trapped = !is_static
                            && profile_placeable_trapped_offset_ != UINT32_MAX
                            && read_i32(base, profile_placeable_trapped_offset_) != 0;
                        if (useable || has_inv) { flags |= object_interact_usable; }
                        if (has_inv) { flags |= object_interact_inventory; }
                        if (locked) { flags |= object_interact_locked; }
                        if (trapped) { flags |= object_interact_trapped; }
                    }
                }
            }
            out_flags[i] = flags;
            break;
        }
        case ObjectType::trigger: {
            uint8_t flags = 0;
            if (profile_trigger_state_propset_type_ != invalid_type_id) {
                const auto ref = find_propset_ref(profile_trigger_state_propset_type_, handle);
                if (ref.storage == ValueStorage::propset && ref.data.propset_ptr) {
                    const auto* hdr = reinterpret_cast<const PropsetHeader*>(ref.data.propset_ptr);
                    if (hdr->alive()) {
                        const auto* base = static_cast<const uint8_t*>(ref.data.propset_ptr) + sizeof(PropsetHeader);
                        const int32_t ttype = profile_trigger_type_offset_ != UINT32_MAX
                            ? read_i32(base, profile_trigger_type_offset_)
                            : 0;
                        const bool has_link_flags = profile_trigger_linked_to_flags_offset_ != UINT32_MAX
                            && read_i32(base, profile_trigger_linked_to_flags_offset_) != 0;
                        bool has_link_target = false;
                        if (has_link_flags && profile_trigger_linked_to_offset_ != UINT32_MAX) {
                            HeapPtr str_ptr{};
                            std::memcpy(&str_ptr, base + profile_trigger_linked_to_offset_, sizeof(HeapPtr));
                            if (str_ptr.value != 0 && !get_string_view(str_ptr).empty()) {
                                has_link_target = true;
                            }
                        }
                        if (ttype == 1 || (has_link_flags && has_link_target)) {
                            flags |= object_interact_usable | object_interact_transition;
                        }
                        const bool trapped = (profile_trigger_trapped_offset_ != UINT32_MAX
                                                 && read_i32(base, profile_trigger_trapped_offset_) != 0)
                            || ttype == 2;
                        if (trapped) {
                            flags |= object_interact_trapped;
                        }
                    }
                }
            }
            out_flags[i] = flags;
            break;
        }
        case ObjectType::item:
        case ObjectType::creature:
            out_flags[i] = object_interact_usable;
            break;
        default:
            break;
        }
    }
    return true;
}

bool Runtime::profile_door_hook_types(std::span<const ObjectHandle> doors,
    std::span<int32_t> out_types)
{
    if (doors.size() != out_types.size()) {
        return false;
    }
    std::fill(out_types.begin(), out_types.end(), -2);
    if (!profile_hook_module_ || !profile_door_hook_type_hook_) {
        return false;
    }
    for (size_t i = 0; i < doors.size(); ++i) {
        if (doors[i].type != ObjectType::door || doors[i].id == object_invalid) {
            continue;
        }
        Value door_val = Value::make_object(doors[i]);
        door_val.type_id = object_subtype_for_tag(ObjectType::door);
        auto result = execute_compiled(profile_hook_module_,
            profile_door_hook_type_hook_, {door_val});
        if (result.ok() && result.value.type_id == int_type() && result.value.data.ival >= -1) {
            out_types[i] = result.value.data.ival;
        }
    }
    return true;
}

bool Runtime::profile_door_hook_types_for_appearances(std::span<const int32_t> appearances,
    std::span<int32_t> out_types)
{
    if (appearances.size() != out_types.size()) {
        return false;
    }
    std::fill(out_types.begin(), out_types.end(), -2);
    if (!profile_hook_module_ || !profile_door_hook_type_for_appearance_hook_) {
        return false;
    }
    for (size_t i = 0; i < appearances.size(); ++i) {
        auto result = execute_compiled(profile_hook_module_,
            profile_door_hook_type_for_appearance_hook_, {Value::make_int(appearances[i])});
        if (result.ok() && result.value.type_id == int_type() && result.value.data.ival >= -1) {
            out_types[i] = result.value.data.ival;
        }
    }
    return true;
}

bool Runtime::profile_cursor_resources(std::span<const std::string_view> roles,
    std::span<std::string> out_resources)
{
    if (roles.size() != out_resources.size()) {
        return false;
    }
    for (auto& out : out_resources) {
        out.clear();
    }
    if (!profile_hook_module_ || !profile_cursor_resource_hook_) {
        return true;
    }
    for (size_t i = 0; i < roles.size(); ++i) {
        if (roles[i].empty()) {
            continue;
        }
        const Value role_val = Value::make_string(alloc_string(roles[i]));
        auto result = execute_compiled(profile_hook_module_, profile_cursor_resource_hook_, {role_val});
        if (result.ok() && result.value.type_id == string_type()
            && result.value.storage == ValueStorage::heap) {
            const StringView res = get_string_view(result.value.data.hptr);
            if (!res.empty()) {
                out_resources[i].assign(res.data(), res.size());
            }
        }
    }
    return true;
}

bool Runtime::profile_replace_sound_radius(ObjectHandle sound,
    float expected, float replacement)
{
    if (sound.type != ObjectType::sound
        || !kernel::objects().valid(sound)
        || !std::isfinite(expected)
        || !std::isfinite(replacement)
        || replacement < 0.0f
        || !profile_hook_module_
        || !profile_replace_sound_radius_hook_) {
        return false;
    }
    Value sound_val = Value::make_object(sound);
    sound_val.type_id = object_subtype_for_tag(ObjectType::sound);
    auto result = execute_compiled(profile_hook_module_,
        profile_replace_sound_radius_hook_,
        {sound_val, Value::make_float(expected), Value::make_float(replacement)});
    return result.ok() && result.value.type_id == bool_type() && result.value.data.bval;
}

void Runtime::register_internal_types()
{
    // Primitive Types - cache IDs for type checking
    void_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("void"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_unspecified,
        .size = 0,
        .alignment = 0,
    });

    int_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("int"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_int,
        .size = sizeof(int32_t),
        .alignment = alignof(int32_t),
    });

    float_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("float"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_float,
        .size = sizeof(float),
        .alignment = alignof(float),
    });

    string_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("string"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_string,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    });

    string_backing_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("__string_backing"),
        .type_kind = TK_opaque,
        .size = 0,
    });

    bool_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("bool"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_bool,
        .size = sizeof(bool),
        .alignment = alignof(bool),
    });

    any_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("any"),
        .type_kind = TK_primitive,
        .primitive_kind = PK_unspecified,
        .size = sizeof(Value),
        .alignment = alignof(Value),
    });

    // Vec3 type (3D vector with x, y, z floats)
    vec3_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("vec3"),
        .type_kind = TK_opaque,
        .size = sizeof(glm::vec3),
        .alignment = alignof(glm::vec3),
    });

    // Object handle (reference to engine-owned object)
    object_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("object"),
        .type_kind = TK_opaque,
        .size = sizeof(ObjectHandle),
        .alignment = alignof(ObjectHandle),
    });

    register_object_subtype("Module", ObjectType::module);
    register_object_subtype("Area", ObjectType::area);
    register_object_subtype("Creature", ObjectType::creature);
    register_object_subtype("Item", ObjectType::item);
    register_object_subtype("Trigger", ObjectType::trigger);
    register_object_subtype("Placeable", ObjectType::placeable);
    register_object_subtype("Door", ObjectType::door);
    register_object_subtype("Waypoint", ObjectType::waypoint);
    register_object_subtype("Encounter", ObjectType::encounter);
    register_object_subtype("Store", ObjectType::store);
    register_object_subtype("Sound", ObjectType::sound);
    register_object_subtype("Player", ObjectType::player);

    // Wildcard types for generic native functions
    any_array_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("array!(?)"),
        .type_kind = TK_any_array,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    });

    any_map_id_ = type_table_.add({
        .name = nw::kernel::strings().intern("map!(?, ?)"),
        .type_kind = TK_any_map,
        .size = sizeof(HeapPtr),
        .alignment = alignof(HeapPtr),
    });

    LOG_F(INFO, "[runtime] Registered {} types", type_table_.types_.size());

    // Register operators for primitive types
    register_primitive_operators();
}

nlohmann::json Runtime::stats() const
{
    auto retention_to_string = [](CompilerStateRetention retention) -> const char* {
        switch (retention) {
        case CompilerStateRetention::full:
            return "full";
        case CompilerStateRetention::source_map:
            return "source_map";
        case CompilerStateRetention::bytecode_only:
            return "none";
        }
        return "unknown";
    };

    size_t module_functions = 0;
    size_t module_globals = 0;
    size_t ast_discarded_count = 0;
    size_t export_count = 0;
    size_t export_with_decl_count = 0;
    size_t export_with_function_abi_count = 0;
    for (const auto& [_, module] : bytecode_cache_) {
        if (!module) { continue; }
        module_functions += module->functions.size();
        module_globals += module->global_count;
    }
    for (const auto& [_, script] : modules_) {
        if (!script) {
            continue;
        }
        if (script->ast_discarded()) {
            ++ast_discarded_count;
        }
        for (const auto& [_export_name, exp] : script->exports()) {
            ++export_count;
            if (exp.decl) {
                ++export_with_decl_count;
            }
            if (exp.function_abi.has_value()) {
                ++export_with_function_abi_count;
            }
        }
    }

    return {
        {"compiler_state_retention", retention_to_string(compiler_state_retention())},
        {"module_count", modules_.size()},
        {"ast_discarded_module_count", ast_discarded_count},
        {"compiled_module_count", bytecode_cache_.size()},
        {"compiled_function_count", module_functions},
        {"global_slot_count", module_globals},
        {"export_count", export_count},
        {"export_with_decl_count", export_with_decl_count},
        {"export_with_function_abi_count", export_with_function_abi_count},
        {"generic_function_template_count", generic_function_templates_.size()},
        {"instantiated_generic_function_count", instantiation_cache_.size()},
        {"instantiated_generic_type_count", type_instantiation_cache_.size()},
        {"source_map_cache_entries", line_offsets_.size()},
        {"compiler_arena_used_bytes", arena_.used()},
        {"compiler_arena_capacity_bytes", arena_.capacity()},
        {"object_component_array_nodes", propsets_ ? propsets_->component_node_count() : 0},
        {"object_component_retained_bytes", propsets_ ? propsets_->component_retained_bytes() : 0},
    };
}

Runtime::CompilerStateRetention Runtime::compiler_state_retention() const noexcept
{
    switch (diagnostic_config_.debug_level) {
    case DebugLevel::full:
        return CompilerStateRetention::full;
    case DebugLevel::source_map:
        return CompilerStateRetention::source_map;
    case DebugLevel::none:
        return CompilerStateRetention::bytecode_only;
    }
    return CompilerStateRetention::source_map;
}

void Runtime::maybe_compact_script_state(Script* script)
{
    if (!script || !script->can_discard_ast()) {
        return;
    }

    auto retention = compiler_state_retention();
    bool should_discard_ast = retention == CompilerStateRetention::bytecode_only
        || (retention == CompilerStateRetention::source_map && script->export_count() == 0);

    if (should_discard_ast) {
        script->discard_ast();
    }

    // Source text must remain alive for any retained AST/decl token views.
    // Only drop source when AST has been compacted.
    if (retention == CompilerStateRetention::bytecode_only && script->ast_discarded()) {
        script->discard_source();
        line_offsets_.erase(String(script->name()));
    }
}

void Runtime::register_generic_function_templates(Script* script)
{
    if (!script) {
        return;
    }

    auto module = String(script->name());
    String module_source(script->text());
    if (module_source.empty()) {
        return;
    }

    bool has_generic_function = false;

    for (auto* node : script->ast().decls) {
        auto* fn = dynamic_cast<FunctionDefinition*>(node);
        if (!fn || !fn->is_generic()) {
            continue;
        }
        has_generic_function = true;

        Runtime::GenericFunctionTemplateKey key{module, fn->identifier()};
        generic_function_templates_[key] = Runtime::GenericFunctionTemplate{
            .type_param_count = static_cast<uint32_t>(fn->type_params.size()),
        };
    }

    if (has_generic_function) {
        generic_template_module_sources_[module] = std::move(module_source);
    } else {
        generic_template_module_sources_.erase(module);
    }
}

const Runtime::GenericFunctionTemplate* Runtime::find_generic_function_template(StringView module, StringView function) const
{
    Runtime::GenericFunctionTemplateKey key{String(module), String(function)};
    auto it = generic_function_templates_.find(key);
    if (it == generic_function_templates_.end()) {
        return nullptr;
    }
    return &it->second;
}

FunctionDefinition* Runtime::materialize_generic_function_template(
    Script* defining_script,
    StringView function_name,
    std::unique_ptr<Script>& template_holder,
    String* error_out)
{
    if (!defining_script) {
        if (error_out) {
            *error_out = "invalid generic template lookup: null defining script";
        }
        return nullptr;
    }

    auto* tpl = find_generic_function_template(defining_script->name(), function_name);
    if (!tpl) {
        return nullptr;
    }

    auto source_it = generic_template_module_sources_.find(defining_script->name());
    if (source_it == generic_template_module_sources_.end()) {
        if (error_out) {
            *error_out = fmt::format(
                "Missing stored source for generic template module '{}'",
                defining_script->name());
        }
        return nullptr;
    }

    String temp_module(defining_script->name());
    template_holder = std::make_unique<Script>(temp_module, source_it->second, defining_script->ctx());
    template_holder->resolve();
    if (template_holder->errors() > 0) {
        if (error_out) {
            *error_out = fmt::format(
                "Failed to resolve stored generic template '{}.{}'",
                defining_script->name(),
                function_name);
        }
        return nullptr;
    }

    for (auto* node : template_holder->ast().decls) {
        auto* fn = dynamic_cast<FunctionDefinition*>(node);
        if (!fn) {
            continue;
        }
        if (fn->identifier() == function_name && fn->is_generic()) {
            return fn;
        }
    }

    if (error_out) {
        *error_out = fmt::format(
            "Stored generic template '{}.{}' missing function declaration",
            defining_script->name(),
            function_name);
    }
    return nullptr;
}

ExecutionResult Runtime::execute_script(Script* script, StringView function_name, const Vector<Value>& args,
    uint64_t gas_limit)
{
    NW_PROFILE_SCOPE_N("smalls.execute_script");
    NW_PROFILE_VALUE(gas_limit);

    BytecodeModule* module = get_or_compile_module(script);
    if (!module) {
        LOG_F(ERROR, "[runtime] Failed to get bytecode for script '{}'", script->name());
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = fmt::format("Failed to get bytecode for script '{}'", script->name()),
            .stack_trace = {},
            .error_module = {},
            .error_location = {},
            .error_snippet = {}};
    }

    const CompiledFunction* function = module->get_function(function_name);
    if (!function) {
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = fmt::format("Function not found: {}", function_name),
            .stack_trace = {},
            .error_module = {},
            .error_location = {},
            .error_snippet = {}};
    }

    return execute_compiled(module, function, args, gas_limit);
}

ExecutionResult Runtime::execute_compiled(BytecodeModule* module, const CompiledFunction* function,
    const Vector<Value>& args, uint64_t gas_limit)
{
    if (!module || !function) {
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = "Invalid compiled function",
            .stack_trace = {},
            .error_module = {},
            .error_location = {},
            .error_snippet = {}};
    }

    return finish_execution(vm_->execute(module, function, args, gas_limit));
}

ExecutionResult Runtime::finish_execution(Value result)
{
    const uint64_t gas_used = vm_->gas_used();
    const bool gas_exhausted = vm_->gas_exhausted();

    if (vm_->failed()) {
        ExecutionResult exec_result{
            .value = Value{},
            .failed = true,
            .error_message = String(vm_->error_message()),
            .stack_trace = vm_->get_stack_trace(),
            .error_module = {},
            .error_location = {},
            .error_snippet = {},
            .gas_used = gas_used,
            .gas_exhausted = gas_exhausted};

        SourceLocation loc;
        StringView module_name;
        if (vm_->get_top_frame_location(loc, module_name)) {
            exec_result.error_location = loc;
            exec_result.error_module = String(module_name);
            StringView line_view;
            if (get_source_line(module_name, loc.range.start.line, line_view)) {
                exec_result.error_snippet = String(line_view);
            }
        }
        vm_->reset();
        return exec_result;
    }

    return ExecutionResult{
        .value = result,
        .failed = false,
        .error_message = {},
        .stack_trace = {},
        .error_module = {},
        .error_location = {},
        .error_snippet = {},
        .gas_used = gas_used,
        .gas_exhausted = gas_exhausted};
}

ExecutionResult Runtime::execute_script(StringView path, StringView function_name, const Vector<Value>& args,
    uint64_t gas_limit)
{
    Script* script = get_module(path);
    if (!script) {
        LOG_F(ERROR, "[runtime] Failed to find or load module '{}'", path);
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = fmt::format("Failed to find or load module '{}'", path),
            .stack_trace = {},
            .error_module = {},
            .error_location = {},
            .error_snippet = {}};
    }
    return execute_script(script, function_name, args, gas_limit);
}

void Runtime::reset_error()
{
    vm_->reset();
}

void Runtime::set_vm_profile_enabled(bool enabled) noexcept
{
    vm_profile_enabled_ = enabled;
}

bool Runtime::is_vm_profile_enabled() const noexcept
{
    return vm_profile_enabled_;
}

void Runtime::set_vm_profile_timing_enabled(bool enabled) noexcept
{
    vm_profile_timing_enabled_ = enabled;
}

bool Runtime::is_vm_profile_timing_enabled() const noexcept
{
    return vm_profile_timing_enabled_;
}

void Runtime::reset_vm_profile() noexcept
{
    vm_opcode_count_.fill(0);
    vm_opcode_ns_.fill(0);
    vm_instruction_count_ = 0;
    vm_native_call_count_ = 0;
    vm_native_call_ns_ = 0;
    vm_native_hist_.clear();
    vm_script_call_hist_.clear();
    vm_propset_get_or_create_count_ = 0;
    vm_propset_get_or_create_ns_ = 0;
    vm_propset_write_field_count_ = 0;
    vm_propset_write_field_ns_ = 0;
    vm_propset_write_site_hist_.clear();
}

VmProfileSnapshot Runtime::vm_profile_snapshot() const
{
    VmProfileSnapshot out;
    out.instruction_count = vm_instruction_count_;
    out.native_call_count = vm_native_call_count_;
    out.native_call_ns = vm_native_call_ns_;
    out.propset_get_or_create_count = vm_propset_get_or_create_count_;
    out.propset_get_or_create_ns = vm_propset_get_or_create_ns_;
    out.propset_write_field_count = vm_propset_write_field_count_;
    out.propset_write_field_ns = vm_propset_write_field_ns_;

    for (size_t i = 0; i < vm_opcode_count_.size(); ++i) {
        if (vm_opcode_count_[i] == 0) {
            continue;
        }
        out.opcodes.push_back(VmOpcodeProfileEntry{
            .opcode = static_cast<uint8_t>(i),
            .count = vm_opcode_count_[i],
            .ns = vm_opcode_ns_[i],
        });
    }

    for (const auto& [name, stats] : vm_native_hist_) {
        out.natives.push_back(VmNativeProfileEntry{
            .name = name,
            .count = stats.first,
            .ns = stats.second,
        });
    }

    for (const auto& [edge, count] : vm_script_call_hist_) {
        auto sep = edge.find(" -> ");
        VmScriptCallProfileEntry entry;
        entry.count = count;
        if (sep != String::npos) {
            entry.caller = edge.substr(0, sep);
            entry.callee = edge.substr(sep + 4);
        } else {
            entry.caller = edge;
        }
        out.script_calls.push_back(std::move(entry));
    }

    for (const auto& [site, count] : vm_propset_write_site_hist_) {
        out.propset_writes.push_back(VmPropsetWriteProfileEntry{
            .site = site,
            .count = count,
        });
    }

    std::sort(out.opcodes.begin(), out.opcodes.end(),
        [](const VmOpcodeProfileEntry& a, const VmOpcodeProfileEntry& b) {
            return a.ns > b.ns;
        });
    std::sort(out.natives.begin(), out.natives.end(),
        [](const VmNativeProfileEntry& a, const VmNativeProfileEntry& b) {
            return a.ns > b.ns;
        });
    std::sort(out.script_calls.begin(), out.script_calls.end(),
        [](const VmScriptCallProfileEntry& a, const VmScriptCallProfileEntry& b) {
            return a.count > b.count;
        });
    std::sort(out.propset_writes.begin(), out.propset_writes.end(),
        [](const VmPropsetWriteProfileEntry& a, const VmPropsetWriteProfileEntry& b) {
            return a.count > b.count;
        });

    return out;
}

void Runtime::record_vm_opcode(uint8_t opcode, uint64_t ns) noexcept
{
    if (!vm_profile_enabled_) {
        return;
    }
    ++vm_instruction_count_;
    ++vm_opcode_count_[opcode];
    vm_opcode_ns_[opcode] += ns;
}

void Runtime::record_vm_native_call(StringView name, uint64_t ns)
{
    if (!vm_profile_enabled_) {
        return;
    }
    ++vm_native_call_count_;
    vm_native_call_ns_ += ns;
    auto& slot = vm_native_hist_[String(name)];
    ++slot.first;
    slot.second += ns;
}

void Runtime::record_vm_script_call(StringView caller, StringView callee)
{
    if (!vm_profile_enabled_) {
        return;
    }
    String key = absl::StrCat(caller, " -> ", callee);
    ++vm_script_call_hist_[std::move(key)];
}

void Runtime::record_propset_get_or_create(uint64_t ns) noexcept
{
    if (!vm_profile_enabled_) {
        return;
    }
    ++vm_propset_get_or_create_count_;
    vm_propset_get_or_create_ns_ += ns;
}

void Runtime::record_propset_write_field(uint64_t ns) noexcept
{
    if (!vm_profile_enabled_) {
        return;
    }
    ++vm_propset_write_field_count_;
    vm_propset_write_field_ns_ += ns;
}

void Runtime::record_propset_write_field_site(TypeID propset_type, uint32_t offset)
{
    if (!vm_profile_enabled_) {
        return;
    }
    String key = fmt::format("{}@{}", type_name(propset_type), offset);
    ++vm_propset_write_site_hist_[std::move(key)];
}

void Runtime::fail(StringView msg)
{
    vm_->fail(msg);
}

bool Runtime::evict_module(StringView module_name)
{
    absl::flat_hash_set<String> selected;
    selected.insert(normalize_module_name(module_name));
    return evict_cached_modules(selected) == 1;
}

size_t Runtime::evict_cached_modules(const absl::flat_hash_set<String>& module_names)
{
    absl::flat_hash_set<String> evicted_paths;
    absl::flat_hash_set<BytecodeModule*> evicted_modules;
    for (const auto& module_name : module_names) {
        auto script_it = modules_.find(module_name);
        if (script_it == modules_.end()) {
            continue;
        }

        // Retained consumers may contain constants/inlined code from this source.
        // Local provenance requires a fresh Runtime until reload is fully tracked.
        if (script_sources_evicted_module_.empty()) { script_sources_evicted_module_ = module_name; }

        auto bytecode_it = bytecode_cache_.find(script_it->second);
        if (bytecode_it != bytecode_cache_.end()) {
            if (bytecode_it->second) {
                // Captures can themselves contain closures from other modules.
                if (evicted_modules.empty()) { cancel_delayed_commands(); }
                evicted_modules.insert(bytecode_it->second.get());
            }
            bytecode_cache_.erase(bytecode_it);
        }

        line_offsets_.erase(module_name);
        if (core_prelude_ == script_it->second) { core_prelude_ = nullptr; }
        if (core_test_ == script_it->second) { core_test_ = nullptr; }
        if (user_prelude_ == script_it->second) { user_prelude_ = nullptr; }
        script_it->second->~Script();
        // Script storage is arena-backed and remains high-water memory until runtime shutdown.
        modules_.erase(script_it);
        evicted_paths.insert(module_name);
    }

    if (evicted_paths.empty()) {
        return 0;
    }

    absl::flat_hash_set<uint32_t> evicted_external_indices;
    for (uint32_t i = 0; i < external_functions_.size(); ++i) {
        auto& ext = external_functions_[i];
        if (ext.is_native() || !evicted_modules.contains(ext.script_module)) {
            continue;
        }

        auto name_it = external_function_names_.find(ext.qualified_name);
        if (name_it != external_function_names_.end() && name_it->second == i) {
            external_function_names_.erase(name_it);
        }
        evicted_external_indices.insert(i);
        ext.qualified_name = {};
        ext.script_module = nullptr;
        ext.func_idx = UINT32_MAX;
        ext.native_wrapper = {};
        ext.native_fast_wrapper = nullptr;
    }

    for (auto& [_, module] : bytecode_cache_) {
        if (!module) { continue; }
        bool invalidated = false;
        for (uint32_t& ext_idx : module->external_indices) {
            if (evicted_external_indices.contains(ext_idx)) {
                ext_idx = UINT32_MAX;
                invalidated = true;
            }
        }
        for (auto& ref : module->global_refs) {
            if (evicted_modules.contains(ref.resolved_module)) {
                ref.resolved_module = nullptr;
                ref.resolved_slot = UINT32_MAX;
                invalidated = true;
            }
        }
        if (invalidated) {
            module->external_refs_resolved = false;
        }
    }

    instantiation_cache_.clear();
    for (const auto& path : evicted_paths) {
        generic_template_module_sources_.erase(path);
    }
    for (auto it = generic_function_templates_.begin(); it != generic_function_templates_.end();) {
        if (evicted_paths.contains(it->first.module)) {
            generic_function_templates_.erase(it++);
        } else {
            ++it;
        }
    }
    return evicted_paths.size();
}

void Runtime::evict_user_modules()
{
    absl::flat_hash_set<String> module_names;
    for (const auto& [name, _] : modules_) {
        if (!name.starts_with("core.")) {
            module_names.insert(name);
        }
    }
    evict_cached_modules(module_names);
}

void Runtime::evict_modules(std::span<const StringView> module_names)
{
    if (module_names.empty()) {
        return;
    }

    absl::flat_hash_set<String> selected;
    selected.reserve(module_names.size());
    for (StringView name : module_names) {
        selected.insert(normalize_module_name(name));
    }

    bool added_dependent = true;
    while (added_dependent) {
        added_dependent = false;
        for (const auto& [name, script] : modules_) {
            if (selected.contains(name) || !script) {
                continue;
            }
            for (const auto& dependency : script->dependencies()) {
                if (selected.contains(normalize_module_name(dependency))) {
                    selected.insert(name);
                    added_dependent = true;
                    break;
                }
            }
        }
    }

    evict_cached_modules(selected);
}

void Runtime::clear_user_cache()
{
    evict_user_modules();
}

namespace {

Vector<size_t> build_line_offsets(StringView text)
{
    Vector<size_t> offsets;
    offsets.push_back(0);
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            offsets.push_back(i + 1);
        }
    }
    return offsets;
}

} // namespace

bool Runtime::get_source_line(StringView module_name, size_t line, StringView& out_line)
{
    if (diagnostic_config_.debug_level == DebugLevel::none) {
        return false;
    }
    if (line == 0) {
        return false;
    }

    auto script_it = modules_.find(module_name);
    if (script_it == modules_.end() || !script_it->second) {
        return false;
    }

    Script* script = script_it->second;
    StringView text = script->text();

    auto offsets_it = line_offsets_.find(module_name);
    if (offsets_it == line_offsets_.end()) {
        auto offsets = build_line_offsets(text);
        offsets_it = line_offsets_.insert({String(module_name), std::move(offsets)}).first;
    }

    const auto& offsets = offsets_it->second;
    if (line > offsets.size()) {
        return false;
    }

    size_t start = offsets[line - 1];
    size_t end = text.size();
    if (line < offsets.size()) {
        end = offsets[line] - 1;
    }

    if (end < start || start >= text.size()) {
        return false;
    }

    if (end > start && text[end - 1] == '\r') {
        end -= 1;
    }

    out_line = text.substr(start, end - start);
    return true;
}

namespace {

const Annotation* find_annotation(const Declaration* decl, StringView name)
{
    if (!decl) { return nullptr; }
    for (const auto& ann : decl->annotations_) {
        if (ann.name.loc.view() == name) {
            return &ann;
        }
    }
    return nullptr;
}

bool script_test_name(const FunctionDefinition* func, const Annotation* test_ann, String& out, String* error_out)
{
    out = func->identifier();
    if (test_ann->args.empty()) { return true; }

    if (test_ann->args.size() != 1 || test_ann->args[0].is_named) {
        if (error_out) {
            *error_out = fmt::format("{}: [[test]] accepts at most one positional string label", func->identifier());
        }
        return false;
    }

    auto* label = dynamic_cast<LiteralExpression*>(test_ann->args[0].value);
    if (!label || !label->data.is<PString>()) {
        if (error_out) {
            *error_out = fmt::format("{}: [[test]] label must be a string literal", func->identifier());
        }
        return false;
    }

    out = String(label->data.as<PString>());
    if (out.empty()) {
        if (error_out) {
            *error_out = fmt::format("{}: [[test]] label must not be empty", func->identifier());
        }
        return false;
    }
    return true;
}

} // namespace

bool Runtime::discover_script_tests(Script* script, BytecodeModule* module, String* error_out)
{
    if (!script || !module) {
        if (error_out) { *error_out = "invalid script test discovery input"; }
        return false;
    }
    if (script->ast_discarded()) {
        if (error_out) {
            *error_out = fmt::format("module '{}' has no retained AST for script test discovery", script->name());
        }
        return false;
    }

    module->script_tests.clear();

    absl::flat_hash_set<String> names;
    for (Statement* stmt : script->ast().decls) {
        auto* func = dynamic_cast<FunctionDefinition*>(stmt);
        if (!func) { continue; }

        const Annotation* test_ann = find_annotation(func, "test");
        if (!test_ann) { continue; }

        if (func->is_generic()) {
            if (error_out) {
                *error_out = fmt::format("{}: [[test]] function cannot be generic", func->identifier());
            }
            return false;
        }
        if (!func->params.empty()) {
            if (error_out) {
                *error_out = fmt::format("{}: [[test]] function must not have parameters", func->identifier());
            }
            return false;
        }
        if (func->type_id_ != void_type()) {
            if (error_out) {
                *error_out = fmt::format("{}: [[test]] function must return void", func->identifier());
            }
            return false;
        }
        if (!func->block) {
            if (error_out) {
                *error_out = fmt::format("{}: [[test]] function must have a body", func->identifier());
            }
            return false;
        }

        String row_name;
        if (!script_test_name(func, test_ann, row_name, error_out)) { return false; }
        if (!names.insert(row_name).second) {
            if (error_out) {
                *error_out = fmt::format("{}: duplicate [[test]] name", row_name);
            }
            return false;
        }

        String function_name = func->identifier();
        const uint32_t function_index = module->get_function_index(function_name);
        if (function_index == UINT32_MAX) {
            if (error_out) {
                *error_out = fmt::format("{}: [[test]] function is not compiled", function_name);
            }
            return false;
        }

        module->script_tests.push_back(ScriptTest{
            .module = module,
            .module_name = String(script->name()),
            .name = std::move(row_name),
            .location = func->identifier_.loc,
            .function_index = function_index,
            .flags = 0,
        });
    }

    module->script_tests_discovered = true;
    return true;
}

BytecodeModule* Runtime::get_or_compile_module(Script* script)
{
    NW_PROFILE_SCOPE_N("smalls.get_or_compile_module");

    auto it = bytecode_cache_.find(script);
    if (it != bytecode_cache_.end()) {
        BytecodeModule* module = it->second.get();
        if (script_tests_enabled_ && module && !module->script_tests_discovered) {
            String test_error;
            if (!discover_script_tests(script, module, &test_error)) {
                LOG_F(ERROR, "[runtime] Script test discovery failed for '{}': {}", script->name(), test_error);
                return nullptr;
            }
        }
        return module;
    }

    // Ensure script is parsed and resolved
    // Note: resolve() calls parse() if needed
    script->resolve();
    register_generic_function_templates(script);

    // Ensure imported modules are compiled first so their exported functions are
    // registered as external functions and can be resolved by this module.
    for (const auto& dep : script->dependencies()) {
        if (dep.empty()) {
            continue;
        }
        Script* dep_script = get_module(dep);
        if (!dep_script) {
            continue;
        }
        (void)get_or_compile_module(dep_script);
    }

    if (script->errors() > 0) {
        LOG_F(ERROR, "[runtime] Script '{}' has errors, cannot compile", script->name());
        bytecode_cache_[script] = nullptr; // cache failure to suppress repeated attempts
        return nullptr;
    }

    // Cache module early to support same-module generic instantiation during compile.
    auto module_uptr = std::make_unique<BytecodeModule>(String(script->name()));
    BytecodeModule* module = module_uptr.get();
    module->cached_strings_rooted = true;
    bytecode_cache_[script] = std::move(module_uptr);

    AstCompiler compiler(script, module, this, diagnostic_context_);

    if (!compiler.compile()) {
        LOG_F(ERROR, "[runtime] Compilation failed for '{}': {}", script->name(), compiler.error_message_);
        bytecode_cache_[script] = nullptr; // downgrade to failed entry; do not retry
        return nullptr;
    }

    if (script_tests_enabled_) {
        String test_error;
        if (!discover_script_tests(script, module, &test_error)) {
            LOG_F(ERROR, "[runtime] Script test discovery failed for '{}': {}", script->name(), test_error);
            bytecode_cache_[script] = nullptr;
            return nullptr;
        }
    }

    // Register this module's script functions as external functions
    // so other modules can call them
    for (uint32_t i = 0; i < module->functions.size(); ++i) {
        const CompiledFunction* func = module->functions[i];
        String qualified_name = String(script->name()) + "." + func->name;

        // Skip if already registered (e.g., native functions)
        if (find_external_function(qualified_name) != UINT32_MAX) {
            continue;
        }

        ExternalFunction ext;
        ext.qualified_name = nw::kernel::strings().intern(qualified_name);
        ext.script_module = module;
        ext.func_idx = i;
        register_external_function(std::move(ext));
    }

    // Resolve external function references
    if (!module->resolve_external_refs(this)) {
        LOG_F(ERROR, "[runtime] Failed to resolve external refs for '{}'", script->name());
        bytecode_cache_[script] = nullptr; // downgrade to failed entry; do not retry
        return nullptr;
    }

    // Allocate module globals storage
    if (module->global_count > 0) {
        module->globals.resize(module->global_count);
    }

    String verify_error;
    const bool verified = verify_bytecode_module(module, this, &verify_error);
    module->verification_attempted = true;
    module->verification_passed = verified;
    module->verification_error = std::move(verify_error);
    if (!verified) {
        LOG_F(ERROR, "[runtime] Bytecode verification failed for '{}': {}",
            script->name(), module->verification_error);
        bytecode_cache_[script] = nullptr;
        return nullptr;
    }

    // Auto-run __init if present.
    // Uses execute_module_init so that lazily-loaded modules (triggered during another
    // script's execution) get their own isolated gas budget rather than draining the
    // parent script's budget.
    if (module->global_count > 0) {
        vm_->execute_module_init(module, default_gas_limit);
    }

    if (!script_tests_enabled_) {
        maybe_compact_script_state(script);
    }

    return module;
}

void Runtime::enumerate_module_globals(GCRootVisitor& visitor)
{
    for (auto& [script, module] : bytecode_cache_) {
        if (!module) { continue; } // null entry = previously failed module
        for (uint32_t i = 0; i < module->global_count; ++i) {
            if (module->globals[i].storage == ValueStorage::heap && module->globals[i].data.hptr.value != 0) {
                visitor.visit_root(&module->globals[i].data.hptr);
            }
        }
        for (HeapPtr& str_ptr : module->cached_strings) {
            if (str_ptr.value != 0) {
                visitor.visit_root(&str_ptr);
            }
        }
    }

    for (auto& root : config_roots_) {
        if (root.value != 0) {
            visitor.visit_root(&root);
        }
    }

    for (auto& root : pinned_roots_) {
        if (root.value != 0) {
            visitor.visit_root(&root);
        }
    }
}

uint32_t Runtime::pin_root(HeapPtr ptr)
{
    if (ptr.value == 0) { return 0; }
    if (gc_) { gc_->write_barrier_root(ptr); }
    if (!pinned_roots_free_.empty()) {
        const uint32_t idx = pinned_roots_free_.back();
        pinned_roots_free_.pop_back();
        pinned_roots_[idx] = ptr;
        return idx + 1;
    }
    const uint32_t idx = static_cast<uint32_t>(pinned_roots_.size());
    // Reserve matching free-list capacity up front so unpin_root() is noexcept
    // and never allocates during publication or destruction.
    pinned_roots_free_.reserve(static_cast<size_t>(idx) + 1);
    pinned_roots_.push_back(ptr);
    return idx + 1;
}

void Runtime::unpin_root(uint32_t slot) noexcept
{
    if (slot == 0 || slot > pinned_roots_.size()) { return; }
    const uint32_t idx = slot - 1;
    if (pinned_roots_[idx].value == 0) { return; }
    pinned_roots_[idx] = HeapPtr{0};
    pinned_roots_free_.push_back(idx);
}

// -- Module System -----------------------------------------------------------

String Runtime::normalize_module_name(StringView path)
{
    String path_str(path);
    for (char& c : path_str) {
        if (c == '/' || c == '\\') {
            c = '.';
        }
    }
    return path_str;
}

ModuleBuilder Runtime::module(StringView path)
{
    return ModuleBuilder(this, path);
}

Script* Runtime::load_module(StringView path, bool report_missing)
{
    if (path.empty()) { return nullptr; }

    String path_str = normalize_module_name(path);

    auto it = modules_.find(path_str);
    if (it != modules_.end()) {
        return it->second;
    }

    // Check for circular dependency
    for (const auto& loading : loading_stack_) {
        if (loading == path_str) {
            String cycle_path;
            for (const auto& mod : loading_stack_) {
                if (!cycle_path.empty()) cycle_path += " -> ";
                cycle_path += mod;
            }
            cycle_path += " -> " + path_str;
            LOG_F(ERROR, "[runtime] Circular dependency detected: {}", cycle_path);
            return nullptr;
        }
    }

    // Add to loading stack
    loading_stack_.push_back(path_str);

    // LOG_F(INFO, "[runtime] Loading module: {}", path);

    // Build registry if we've added module paths since last build
    if (resman_needs_build_) {
        resman_.build_registry();
        resman_needs_build_ = false;
    }

    // Convert module name to resource path (dots to slashes)
    auto resource_path = module_name_to_path(path_str, "");
    String resref_str = path_to_string(resource_path);

    // Load via resman (includes module paths, falls back to kernel resman)
    auto data = resman_.demand({Resref(resref_str), ResourceType::smalls});

    if (!data.bytes.size()) {
        if (report_missing) { LOG_F(ERROR, "[runtime] Failed to load module: {}", path); }
        loading_stack_.pop_back();
        return nullptr;
    }

    // Create and parse script using runtime allocator
    void* mem = allocator()->allocate(sizeof(Script), alignof(Script));
    auto* script = new (mem) Script(std::move(data), diagnostic_context_);
    script->parse();
    script->resolve();

    modules_.emplace(path_str, script);

    // Remove from loading stack
    loading_stack_.pop_back();

    return script;
}

Script* Runtime::load_module_from_source(StringView path, StringView source)
{
    String path_str = normalize_module_name(path);

    // Check if already loaded
    auto it = modules_.find(path_str);
    if (it != modules_.end()) {
        return it->second;
    }

    // Check for circular dependency
    for (const auto& loading : loading_stack_) {
        if (loading == path_str) {
            String cycle_path;
            for (const auto& mod : loading_stack_) {
                if (!cycle_path.empty()) cycle_path += " -> ";
                cycle_path += mod;
            }
            cycle_path += " -> " + path_str;
            LOG_F(ERROR, "[runtime] Circular dependency detected: {}", cycle_path);
            return nullptr;
        }
    }

    // Add to loading stack
    loading_stack_.push_back(path_str);

    LOG_F(INFO, "[runtime] Loading module from source: {}", path_str);

    // Create and parse script from source using runtime allocator
    void* mem = allocator()->allocate(sizeof(Script), alignof(Script));
    auto* script = new (mem) Script(path_str, source, diagnostic_context_);
    script->parse();
    script->resolve();

    modules_.emplace(path_str, script);

    // Remove from loading stack
    loading_stack_.pop_back();

    return script;
}

Script* Runtime::get_module(StringView path)
{
    String path_str = normalize_module_name(path);
    auto it = modules_.find(path_str);
    if (it != modules_.end()) {
        return it->second;
    }
    return load_module(path);
}

String Runtime::path_to_module_name(const std::filesystem::path& filepath,
    const std::filesystem::path& base_path) const
{
    namespace fs = std::filesystem;

    fs::path relative = filepath;
    if (!base_path.empty()) {
        std::error_code ec;
        relative = fs::relative(filepath, base_path, ec);
        if (ec) {
            return {};
        }
    }

    String stem = path_to_string(relative.replace_extension());
    if (stem.empty()) {
        return {};
    }

    for (char& c : stem) {
        if (c == '/' || c == '\\') {
            c = '.';
        }
    }

    return stem;
}

std::filesystem::path Runtime::module_name_to_path(StringView module_name,
    StringView extension) const
{
    String path_str(module_name);

    for (char& c : path_str) {
        if (c == '.') {
            c = '/';
        }
    }

    path_str += extension;
    return std::filesystem::path(path_str);
}

void Runtime::add_module_path(const std::filesystem::path& path)
{
    namespace fs = std::filesystem;
    if (fs::exists(path) && fs::is_directory(path)) {
        fs::path canonical = fs::canonical(path);
        for (const auto& existing : module_paths_) {
            if (existing == canonical) {
                return;
            }
        }

        module_paths_.push_back(canonical);
        void* ptr = allocator()->allocate(sizeof(StaticDirectory), alignof(StaticDirectory));
        if (resman_.is_frozen()) {
            resman_.unfreeze();
        }
        resman_.add_custom_container(new (ptr) StaticDirectory(path, allocator()));
        resman_needs_build_ = true;
        if (!config_array_cache_.empty() && config_sources_invalidated_path_.empty()) {
            config_sources_invalidated_path_ = path_to_string(canonical);
        }
        config_array_cache_.clear();
        config_source_cache_.clear();
        LOG_F(INFO, "[runtime] Added module path: {}", path_to_string(path));
    } else {
        LOG_F(WARNING, "[runtime] Module path does not exist or is not a directory: {}", path_to_string(path));
    }
}

const std::filesystem::path& Runtime::select_package_directory(StringView package_root)
{
    namespace fs = std::filesystem;
    if (!selected_package_directory_.empty()) {
        if (selected_package_directory_.filename() != package_root) {
            throw std::runtime_error(fmt::format(
                "runtime: package '{}' was already selected for this service generation",
                selected_package_directory_.filename().string()));
        }
        return selected_package_directory_;
    }

    for (const auto& path : module_paths_) {
        if (path.filename() != package_root) { continue; }
        if (!fs::is_regular_file(path / "package.json")) {
            throw std::runtime_error(fmt::format(
                "runtime: selected package directory '{}' has no package.json",
                path.string()));
        }
        if (!selected_package_directory_.empty()) {
            throw std::runtime_error(fmt::format(
                "runtime: multiple directories provide selected package '{}': '{}' and '{}'",
                package_root, selected_package_directory_.string(), path.string()));
        }
        selected_package_directory_ = path;
    }

    if (selected_package_directory_.empty()) {
        throw std::runtime_error(fmt::format(
            "runtime: selected package '{}' was not found in the module paths",
            package_root));
    }
    return selected_package_directory_;
}

Script* Runtime::core_prelude()
{
    if (!core_prelude_) {
        for (const auto& loading : loading_stack_) {
            if (loading == "core.prelude") {
                return nullptr;
            }
        }
        core_prelude_ = load_module("core.prelude");
    }
    return core_prelude_;
}

Script* Runtime::core_test()
{
    if (!core_test_) {
        for (const auto& loading : loading_stack_) {
            if (loading == "core.test") {
                return nullptr;
            }
        }
        core_test_ = load_module("core.test");
    }
    return core_test_;
}

void Runtime::record_test_result(StringView name, bool passed)
{
    test_count_ += 1;
    if (!passed) {
        test_failures_ += 1;
        fmt::print(stderr, "  FAIL: {}\n", name);
    } else {
        fmt::print("  PASS: {}\n", name);
    }
}

void Runtime::reset_test_state()
{
    test_count_ = 0;
    test_failures_ = 0;
}

void Runtime::report_test_summary()
{
    fmt::print("  Tests: {} passed, {} failed, {} total\n",
        test_count_ - test_failures_, test_failures_, test_count_);
    if (test_failures_ > 0) {
        fail("test failures");
    }
}

void Runtime::set_script_tests_enabled(bool enabled) noexcept
{
    script_tests_enabled_ = enabled;
}

std::span<const ScriptTest> Runtime::module_tests(Script* script)
{
    if (!script_tests_enabled_ || !script) {
        return {};
    }

    BytecodeModule* module = get_or_compile_module(script);
    return module_tests(module);
}

std::span<const ScriptTest> Runtime::module_tests(const BytecodeModule* module) const noexcept
{
    if (!module) {
        return {};
    }
    return std::span<const ScriptTest>{module->script_tests.data(), module->script_tests.size()};
}

const ScriptTest* Runtime::module_test(Script* script, StringView name)
{
    auto tests = module_tests(script);
    for (const ScriptTest& test : tests) {
        if (test.name == name) {
            return &test;
        }
    }
    return nullptr;
}

ExecutionResult Runtime::execute_test(const ScriptTest& test, uint64_t gas_limit)
{
    if (!test.module || test.function_index >= test.module->functions.size()) {
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = fmt::format("{}::{}: invalid script test row", test.module_name, test.name),
            .stack_trace = {},
            .error_module = test.module_name,
            .error_location = test.location,
            .error_snippet = {}};
    }

    const CompiledFunction* function = test.module->functions[test.function_index];
    ExecutionResult result = execute_compiled(test.module, function, {}, gas_limit);
    if (!result.ok()) {
        if (result.error_module.empty()) {
            result.error_module = test.module_name;
        }
        if (result.error_location.range.start.line == 0) {
            result.error_location = test.location;
        }
        if (result.error_snippet.empty() && result.error_location.range.start.line != 0) {
            StringView line_view;
            if (get_source_line(result.error_module, result.error_location.range.start.line, line_view)) {
                result.error_snippet = String(line_view);
            }
        }
        result.error_message = fmt::format("{}::{}: {}", test.module_name, test.name, result.error_message);
    }
    return result;
}

ExecutionResult Runtime::execute_test(Script* script, StringView name, uint64_t gas_limit)
{
    const ScriptTest* test = module_test(script, name);
    if (!test) {
        String module_name = script ? String(script->name()) : String{};
        return ExecutionResult{
            .value = Value{},
            .failed = true,
            .error_message = fmt::format("{}::{}: script test not found", module_name, name),
            .stack_trace = {},
            .error_module = std::move(module_name),
            .error_location = {},
            .error_snippet = {}};
    }
    return execute_test(*test, gas_limit);
}

Vector<ExecutionResult> Runtime::execute_tests(Script* script, uint64_t gas_limit)
{
    auto tests = module_tests(script);
    Vector<ExecutionResult> results;
    results.reserve(tests.size());
    for (const ScriptTest& test : tests) {
        results.push_back(execute_test(test, gas_limit));
    }
    return results;
}

// Core stdlib native registration lives in lib/nw/smalls/native/*.

const ModuleInterface* Runtime::get_native_module(StringView module_path) const
{
    String normalized(module_path);
    for (char& c : normalized) {
        if (c == '/' || c == '\\') {
            c = '.';
        }
    }

    for (const auto& interface : native_interfaces_) {
        if (interface.module_path == normalized) {
            return &interface;
        }
    }
    return nullptr;
}

uint32_t Runtime::register_native_function(NativeFunction func)
{
    if (!func.fast_wrapper) {
        if (auto* fast = func.wrapper.target<NativeFunctionPointer>()) {
            func.fast_wrapper = *fast;
        }
    }

    uint32_t native_idx = static_cast<uint32_t>(native_functions_.size());
    native_function_names_[func.name] = native_idx;

    // Also register as external function for unified CALLEXT
    ExternalFunction ext;
    ext.qualified_name = nw::kernel::strings().intern(func.name);
    ext.metadata = func.metadata;
    ext.script_module = nullptr; // marks as native
    ext.func_idx = native_idx;
    ext.native_wrapper = func.wrapper;
    ext.native_fast_wrapper = func.fast_wrapper;
    register_external_function(std::move(ext));

    native_functions_.push_back(std::move(func));
    return native_idx;
}

const NativeFunction* Runtime::get_native_function(uint32_t index) const
{
    if (index >= native_functions_.size()) {
        return nullptr;
    }
    return &native_functions_[index];
}

uint32_t Runtime::find_native_function(StringView name) const
{
    auto it = native_function_names_.find(name);
    if (it != native_function_names_.end()) {
        return it->second;
    }
    return UINT32_MAX;
}

void Runtime::bind_native_function_return_type(StringView qualified_name, TypeID return_type)
{
    uint32_t native_idx = find_native_function(qualified_name);
    if (native_idx != UINT32_MAX && native_idx < native_functions_.size()) {
        native_functions_[native_idx].metadata.return_type = return_type;
    }

    uint32_t external_idx = find_external_function(qualified_name);
    if (external_idx != UINT32_MAX && external_idx < external_functions_.size()) {
        external_functions_[external_idx].metadata.return_type = return_type;
    }
}

// -- External Function Registry ----------------------------------------------

uint32_t Runtime::register_external_function(ExternalFunction func)
{
    auto it = external_function_names_.find(func.qualified_name);
    if (it != external_function_names_.end()) {
        return it->second;
    }
    uint32_t index = static_cast<uint32_t>(external_functions_.size());
    external_function_names_[func.qualified_name] = index;
    external_functions_.push_back(std::move(func));
    return index;
}

const ExternalFunction* Runtime::get_external_function(uint32_t index) const
{
    if (index >= external_functions_.size()) {
        return nullptr;
    }
    if (!external_functions_[index].qualified_name) {
        return nullptr;
    }
    return &external_functions_[index];
}

uint32_t Runtime::find_external_function(StringView qualified_name) const
{
    InternedString interned = nw::kernel::strings().intern(qualified_name);
    auto it = external_function_names_.find(interned);
    if (it != external_function_names_.end()) {
        return it->second;
    }

    // Native generics are referenced with a mangled suffix (e.g. core.array.map!(int,int)).
    // Allow resolving to the base generic implementation (core.array.map) when a concrete
    // specialization is not registered.
    size_t generic_pos = qualified_name.find("!(");
    if (generic_pos != StringView::npos) {
        StringView base_name = qualified_name.substr(0, generic_pos);
        InternedString base_interned = nw::kernel::strings().intern(base_name);
        auto bit = external_function_names_.find(base_interned);
        if (bit != external_function_names_.end()) {
            return bit->second;
        }
    }
    return UINT32_MAX;
}

} // namespace nw::smalls

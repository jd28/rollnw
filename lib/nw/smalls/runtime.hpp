#pragma once

#include "../util/field_edit_failure.hpp"

#include "../i18n/LocString.hpp"
#include "../i18n/TextRef.hpp"
#include "../kernel/Kernel.hpp"
#include "../objects/CreatureClasses.hpp"
#include "../objects/ObjectDisplay.hpp"
#include "../objects/ObjectHandle.hpp"
#include "../objects/ObjectInspection.hpp"
#include "../objects/ObjectList.hpp"
#include "../resources/ResourceManager.hpp"
#include "../rules/RuntimeObject.hpp"
#include "../util/HandlePool.hpp"
#include "Array.hpp"
#include "Context.hpp"
#include "GarbageCollector.hpp"
#include "ScriptHeap.hpp"
#include "SourceLocation.hpp"
#include "Token.hpp"
#include "data_sources.hpp"
#include "data_spec.hpp"
#include "profile_catalogues.hpp"
#include "profile_previews.hpp"
#include "profile_records.hpp"
#include "propset_snapshot.hpp"
#include "propset_views.hpp"
#include "script_sources.hpp"
#include "types.hpp"

#include <fmt/format.h>

#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <array>
#include <cstring>
#include <functional>
#include <glm/vec3.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <typeindex>

namespace nw {
class PreparedObjectFields;
class PreparedObjectStrings;
struct AreaTileFieldRow;
struct EquipmentChange;
struct ObjectSpatialState;
}

namespace nw::smalls {

class PropsetRecordBindings;
struct PropsetRecordAssignment;
struct PropsetRecordTarget;

struct ProfileBlueprintInitialization {
    ObjectHandle object{};
    std::string_view name;
    std::string_view last_name;
    int32_t race = -1;
    int32_t class_id = -1;
    int32_t base_item = -1;
};

// Local, copied candidate data. Binding indices belong to the supplied Runtime
// generation; offsets select the column identified by that binding's primitive.
// Read rows use UINT32_MAX for after. Writes precede reads; each slot occurs once.
struct ProfilePrimitiveCandidate {
    ObjectHandle owner{};
    uint32_t binding = 0;
    uint32_t element = 0;
    uint32_t before = 0;
    uint32_t after = UINT32_MAX;
};

struct ProfilePrimitiveValues {
    std::span<const int32_t> integers;
    std::span<const float> reals;
    std::span<const uint8_t> booleans;
};

struct ProfileAbilityPolicy {
    float range = 0.0f;
    float aoe_radius = 0.0f;
    uint32_t cast_ticks = 0;
    bool valid = false;
};

struct ProfileAbilityBeginResult {
    int32_t status = 0;
    std::array<int32_t, 4> context{};
};

struct ProfileAbilityImpactResult {
    int32_t status = 0;
    uint32_t applied_effects = 0;
    uint32_t affected_count = 0;
};

// Startup-cached propset ResRef slots for profile-isolated lifecycle and
// conversation lookup. Zero string/schema lookups occur at dispatch time.
enum class ObjectScriptSlot : uint8_t {
    creature_on_spawn = 0,
    creature_on_death,
    creature_on_attacked,
    creature_on_damaged,
    creature_on_conversation,
    creature_on_heartbeat,
    creature_on_user_defined,
    creature_conversation,
    door_on_open,
    door_on_closed,
    door_on_damaged,
    door_on_death,
    door_on_click,
    door_on_heartbeat,
    door_on_user_defined,
    door_conversation,
    placeable_on_used,
    placeable_on_open,
    placeable_on_closed,
    placeable_on_inventory_disturbed,
    placeable_on_damaged,
    placeable_on_death,
    placeable_on_heartbeat,
    placeable_on_user_defined,
    placeable_conversation,
    trigger_on_enter,
    trigger_on_exit,
    trigger_on_heartbeat,
    trigger_on_user_defined,
    count,
};

struct ProfileScriptFieldBinding {
    TypeID propset_type = invalid_type_id;
    uint32_t field_offset = UINT32_MAX;
};

// Flat C-function-pointer hooks bound by nw-gameplay's JournalState during script
// execution so core.journal works without nw-core depending on nw-gameplay.
struct JournalScriptHooks {
    void* userdata = nullptr;
    bool (*add_entry)(void* userdata, ObjectHandle actor, StringView quest_tag, int32_t entry_id, bool allow_override) = nullptr;
    bool (*remove_entry)(void* userdata, ObjectHandle actor, StringView quest_tag) = nullptr;
    int32_t (*get_entry)(void* userdata, ObjectHandle actor, StringView quest_tag) = nullptr;
    bool (*is_completed)(void* userdata, ObjectHandle actor, StringView quest_tag) = nullptr;
    bool (*set_objective)(void*, ObjectHandle, StringView, StringView, int32_t, int32_t, int32_t, int32_t, bool) = nullptr;
    int32_t (*objective_progress)(void*, ObjectHandle, StringView, StringView, int32_t) = nullptr;
};

// Forward declarations
struct BraceInitLiteral;
struct BytecodeModule;
struct CompiledFunction;
struct FunctionDefinition;
struct GCRootVisitor;
struct IArray;
struct ModuleBuilder;
struct NativeValueTypeLayout;
struct NativeStructLayout;
struct Script;
struct ScriptTest;
struct Token;
struct VirtualMachine;
class PropsetPoolManager;
class ObjectValueComponent;
struct ObjectValueOwner;
struct Runtime;
class DelayedCommands;

struct StringRepr {
    HeapPtr backing;
    uint32_t offset;
    uint32_t length;
};

// == Value ===================================================================
// ============================================================================

/// Storage location for a Value
enum class ValueStorage : uint8_t {
    immediate, // Primitives: int, float, bool, ObjectHandle
    heap,      // HeapPtr: strings, structs, arrays, maps
    stack,     // stack_offset: frame-relative offset into CallFrame::stack_
    propset,   // propset_ptr: raw pointer into PropsetPoolManager chunk
};

/// Runtime value representation
struct Value {
    TypeID type_id = invalid_type_id;
    ValueStorage storage = ValueStorage::immediate;

    union {
        bool bval;             // bool primitives
        int32_t ival;          // int primitives
        float fval;            // float primitives
        ObjectHandle oval;     // Game entity IDs (creatures, items, etc.)
        HeapPtr hptr;          // Script heap: strings, structs, arrays
        uint64_t handle;       // Engine-managed arrays: TypedHandle or component bits
        uint32_t stack_offset; // Frame stack: offset into CallFrame::stack_
        uint8_t* propset_ptr;  // PropsetPool: raw pointer to PropsetHeader in chunk
    } data = {.ival = 0};

    Value() = default;
    explicit Value(TypeID tid)
        : type_id(tid)
    {
    }

    static Value make_bool(bool v);
    static Value make_int(int32_t v);
    static Value make_float(float v);
    static Value make_string(HeapPtr ptr);
    static Value make_object(ObjectHandle obj);
    static Value make_heap(HeapPtr ptr, TypeID tid);
    static Value make_stack(uint32_t offset, TypeID tid);
    static Value make_unmanaged_array(TypedHandle h, TypeID array_type_id);
    static Value make_object_component_array(HeapPtr ptr, TypeID array_type_id);
};

// == Value Hashing/Equality ==================================================

struct ValueHash {
    size_t operator()(const Value& v) const noexcept;
};

struct ValueEq {
    bool operator()(const Value& a, const Value& b) const noexcept;
};

// == ScriptClosure ===========================================================

/// C++ representation of a smalls closure reference for use in native struct fields.
/// 4 bytes, POD. Zero = no callback.
struct ScriptClosure {
    HeapPtr ptr{0};
    explicit operator bool() const { return ptr.value != 0; }
};

/// C++ representation of a smalls string field for use in native struct fields.
/// 4 bytes, POD. Matches the HeapPtr layout that smalls uses for string struct fields.
struct ScriptString {
    HeapPtr ptr{0};
    explicit operator bool() const { return ptr.value != 0; }
    StringView view(const Runtime& rt) const;
};

enum class ProfileValidationStatus : int32_t { accepted,
    rejected,
    conflict,
    unavailable };
struct ScriptValidationResult {
    int32_t status = int32_t(ProfileValidationStatus::unavailable);
    ScriptString diagnostic;
};

// == Closure Support =========================================================

/// Upvalue - A box that references a captured variable
/// When "open": location points to a register in the enclosing frame
/// When "closed": location points to &closed, value has been moved to heap
struct Upvalue {
    HeapPtr heap_ptr{0};
    Value* location = nullptr; // Points to register (open) or &closed (closed)
    Value closed;              // Storage when upvalue is closed
    Upvalue* next = nullptr;   // Linked list for frame's open upvalues

    bool is_open() const noexcept { return location != &closed; }
};

struct CompiledFunction;
struct BytecodeModule;

/// Closure - A function + captured environment
/// Stored on the heap, referenced by Value with TK_function type
struct Closure {
    const CompiledFunction* function = nullptr;
    BytecodeModule* module = nullptr;
    Vector<Upvalue*> upvalues;

    Closure() = default;
    Closure(const CompiledFunction* func, BytecodeModule* mod)
        : function(func)
        , module(mod)
    {
    }
};

// == Operator Registry =======================================================

/// Function signature for binary operator execution
using BinaryOpExecutor = std::function<Value(const Value&, const Value&)>;

/// Function signature for unary operator execution
using UnaryOpExecutor = std::function<Value(const Value&)>;

/// Reference to a script-defined function (persists after AST discarded)
struct ScriptFunctionRef {
    String module_path;   // e.g., "core.math"
    String function_name; // e.g., "add_point"

    bool operator==(const ScriptFunctionRef& other) const
    {
        return module_path == other.module_path && function_name == other.function_name;
    }
};

/// Metadata for a binary operator overload
struct BinaryOpOverload {
    TypeID lhs_type;
    TypeID rhs_type;
    TypeID result_type;
    BinaryOpExecutor execute;                     // Native operator implementation
    std::optional<ScriptFunctionRef> script_func; // Script operator (if defined)
};

/// Metadata for a unary operator overload
struct UnaryOpOverload {
    TypeID operand_type;
    TypeID result_type;
    UnaryOpExecutor execute;                      // Native operator implementation
    std::optional<ScriptFunctionRef> script_func; // Script operator (if defined)
};

// == Handle System ===========================================================

/// Ownership mode for native handles
enum class OwnershipMode : uint8_t {
    VM_OWNED,     // Created by scripts, GC can free
    ENGINE_OWNED, // Engine manages lifetime, never GC'd
    BORROWED,     // Temporary reference, never GC'd
};

/// Entry in handle registry tracking a single handle
struct HandleEntry {
    HeapPtr vm_value;   // VM heap Value containing this handle
    OwnershipMode mode; // Ownership mode for this handle
};

// == MapInstance =============================================================

struct MapInstance {
    TypeID key_type;
    TypeID value_type;
    uint32_t iteration_count = 0;
    absl::flat_hash_map<Value, Value, ValueHash, ValueEq> data;

    MapInstance(TypeID k, TypeID v)
        : key_type(k)
        , value_type(v)
    {
    }

    ~MapInstance() = default;
};

struct MapIterator {
    HeapPtr map_ptr;
    absl::flat_hash_map<Value, Value, ValueHash, ValueEq>::iterator current;
    absl::flat_hash_map<Value, Value, ValueHash, ValueEq>::iterator end;
};

// == Module Interface Metadata ===============================================
// ============================================================================

/// Metadata for a native function parameter
struct ParamMetadata {
    String name;
    TypeID type_id;
};

/// Metadata for a native function
struct FunctionMetadata {
    String name;
    TypeID return_type;
    Vector<ParamMetadata> params;
};

/// Interface definition for a native module (for .smalli generation)
struct ModuleInterface {
    String module_path;
    Vector<String> opaque_types;
    Vector<FunctionMetadata> functions;
};

/// Signature for native function wrappers called by the VM
using NativeFunctionPointer = Value (*)(Runtime*, const Value*, uint8_t);
using NativeFunctionWrapper = std::function<Value(Runtime*, const Value*, uint8_t)>;

/// Metadata and wrapper for a registered native function
struct NativeFunction {
    String name;
    NativeFunctionWrapper wrapper;
    NativeFunctionPointer fast_wrapper = nullptr;
    FunctionMetadata metadata;
};

/// Unified external function (native or cross-module script)
/// Used by CALLEXT opcode to call functions outside the current module
struct ExternalFunction {
    InternedString qualified_name;
    FunctionMetadata metadata;

    // If script_module != nullptr, this is a cross-module script function
    // Otherwise it's a native function
    BytecodeModule* script_module = nullptr;
    uint32_t func_idx = 0;

    // Only valid for native functions (script_module == nullptr)
    NativeFunctionWrapper native_wrapper;
    NativeFunctionPointer native_fast_wrapper = nullptr;

    bool is_native() const { return script_module == nullptr; }
};

// == Execution Result ========================================================

/// Result of script execution with error information
struct ExecutionResult {
    Value value;
    bool failed;
    String error_message;
    String stack_trace;
    String error_module;
    SourceLocation error_location;
    String error_snippet;
    uint64_t gas_used = 0;
    bool gas_exhausted = false;

    bool ok() const { return !failed; }
    explicit operator bool() const { return !failed; }
};

struct VmOpcodeProfileEntry {
    uint8_t opcode = 0;
    uint64_t count = 0;
    uint64_t ns = 0;
};

struct VmNativeProfileEntry {
    String name;
    uint64_t count = 0;
    uint64_t ns = 0;
};

struct VmScriptCallProfileEntry {
    String caller;
    String callee;
    uint64_t count = 0;
};

struct VmPropsetWriteProfileEntry {
    String site;
    uint64_t count = 0;
};

struct VmProfileSnapshot {
    uint64_t instruction_count = 0;
    uint64_t native_call_count = 0;
    uint64_t native_call_ns = 0;

    uint64_t propset_get_or_create_count = 0;
    uint64_t propset_get_or_create_ns = 0;
    uint64_t propset_write_field_count = 0;
    uint64_t propset_write_field_ns = 0;

    Vector<VmOpcodeProfileEntry> opcodes;
    Vector<VmNativeProfileEntry> natives;
    Vector<VmScriptCallProfileEntry> script_calls;
    Vector<VmPropsetWriteProfileEntry> propset_writes;
};

// == VM ======================================================================
// ============================================================================

struct Runtime : public nw::kernel::Service {
    const static std::type_index type_index;

    /// Roots a contiguous batch of temporary Values on Runtime::stack_.
    ///
    /// ScopedRoots owns only the suffix added after construction. Values are
    /// copied into the stack so callers cannot retain references invalidated by
    /// a later vector growth. Scopes must unwind in LIFO order.
    class ScopedRoots {
    public:
        explicit ScopedRoots(Runtime& runtime, size_t expected_roots = 0);
        ~ScopedRoots() noexcept;

        ScopedRoots(const ScopedRoots&) = delete;
        ScopedRoots& operator=(const ScopedRoots&) = delete;
        ScopedRoots(ScopedRoots&&) = delete;
        ScopedRoots& operator=(ScopedRoots&&) = delete;

        void add(Value value);

    private:
        friend struct Runtime;
        Runtime* runtime_ = nullptr;
        size_t marker_ = 0;
    };

    /// Non-LIFO indexed GC root pinning for movable prepared tokens that
    /// outlive a stack scope. Returns a 1-based slot (0 if ptr is null).
    /// unpin_root() is O(1), noexcept, and never allocates.
    uint32_t pin_root(HeapPtr ptr);
    void unpin_root(uint32_t slot) noexcept;
    size_t pinned_root_count() const noexcept { return pinned_roots_.size() - pinned_roots_free_.size(); }

    explicit Runtime(MemoryResource* scope);
    ~Runtime(); // Needed for unique_ptr dtor

    virtual void initialize(nw::kernel::ServiceInitTime time) override;
    void register_internal_types();
    virtual nlohmann::json stats() const override;

    // One immutable adapter for this Runtime's explicitly selected profile.
    // Registration is a bootstrap singleton, not a per-object operation. No
    // adapter is installed implicitly by schema names or resource contents.
    using ProfileArchiveMigration = bool (*)(std::span<const nlohmann::json>, std::span<nlohmann::json>, std::string&);
    bool register_profile_archive_migration(StringView profile, ProfileArchiveMigration migration, std::string& error);
    bool profile_archive_migration_available() const noexcept { return profile_archive_migration_ != nullptr; }
    // <=16 bounded object envelopes; null output retains original source, object
    // output replaces it. Caller owns source byte/depth bounds and originals/digests.
    // No native/file writes. Output is atomic even if the trusted adapter fails.
    bool migrate_profile_archives(std::span<const nlohmann::json> input,
        std::span<nlohmann::json> output, std::string& error);

    static constexpr uint64_t default_gas_limit = 100000;

    /// Executes a script function
    /// @param script The script to execute
    /// @param function_name The function to call (default: "main")
    /// @param args Arguments to pass
    /// @return ExecutionResult with value and error information
    ExecutionResult execute_script(Script* script, StringView function_name, const Vector<Value>& args = {},
        uint64_t gas_limit = default_gas_limit);

    /// Executes a pre-resolved compiled function.
    ExecutionResult execute_compiled(BytecodeModule* module, const CompiledFunction* function,
        const Vector<Value>& args = {}, uint64_t gas_limit = default_gas_limit);

    /// Executes a script function by script path
    ExecutionResult execute_script(StringView path, StringView function_name, const Vector<Value>& args = {},
        uint64_t gas_limit = default_gas_limit);

    /// Executes the selected package's validated object-instantiation hook.
    bool profile_object_instantiated(ObjectHandle object);

    /// Initializes a detached batch of new blueprints through the selected
    /// package. The runtime transposes these flat rows into the Smalls hook's
    /// parallel arrays at the language boundary.
    [[nodiscard]] bool profile_initialize_blueprints(
        std::span<const ProfileBlueprintInitialization> rows,
        String& diagnostic);

    // Selected-profile display producers. Nonempty batches require their hook;
    // <=4096 live homogeneous handles, names <=128. Atomic owned outputs;
    // missing hooks/malformed results/stale handles reject without publication.
    // Item modes retain the current display protocol's 0..2 range. Name text
    // <=16 KiB per entry / 1 MiB aggregate; no VM/text-catalog borrow escapes.
    // <=4096 distinct live owners, input-ordered owned animation names. Optional
    // profile hook; absence preserves native holds. Atomic output on failure.
    bool profile_object_animations(std::span<const ObjectHandle> input, std::span<Resref> output, String& error);
    bool profile_item_displays(std::span<const ObjectHandle> input, std::span<int32_t> output, String& error);
    bool profile_marker_displays(std::span<const ObjectHandle> input, std::span<ObjectMarkerDisplay> output, String& error);
    bool profile_sound_displays(std::span<const ObjectHandle> input, std::span<ObjectSoundDisplay> output, String& error);
    bool profile_creature_names(std::span<const ObjectNameSelection> input, std::span<LocString> output, String& error);
    bool profile_displays_available() const noexcept;
    bool profile_inspections_available() const noexcept;
    bool profile_lists_available() const noexcept;
    bool profile_classes_available() const noexcept;
    bool profile_information_available() const noexcept;

    // Optional preview_resources hook: <=16 distinct live owners -> aligned owned
    // selections, each preserving min(total,16) resource rows. Missing hook means
    // empty selections. <=1 MiB retained data; malformed input/results preserve
    // every output. No resource reads, native allocation or host scope admission.
    bool profile_preview_resources(std::span<const ObjectHandle> input,
        std::span<ProfilePreviewResources> output, String& error);

    // One selected profile's declaration batch; no object reads or grants.
    // Optional hook: absence produces an empty batch. Bounded owned output
    // survives VM/source compaction; failure preserves the previous output.
    bool profile_replication_views(std::vector<PropsetViewDefinition>& output, String& error);

    // Optional propset_assignments hook: <=4096 unique named pairs, <=1 MiB
    // owned metadata. Missing hook means none; failure preserves prior output.
    // Raw-assignment eligibility only, with no field lookup, mutation or grant.
    bool profile_propset_assignments(std::vector<PropsetAssignmentDefinition>& output, String& error);

    // Optional text_assignments hook: explicit generic native text destinations,
    // <=4096 names/1 MiB owned metadata. Absent means none; atomic output.
    bool profile_text_assignments(std::vector<TextAssignmentDefinition>& output, String& error);

    // Optional native tile declarations: <=11 rows/16 KiB; absent means none.
    // Cold metadata only, no grants or geometry policy. Atomic owned output.
    bool profile_tile_assignments(std::vector<TileFieldDefinition>& output, String& error);
    // Trusted profile policy over copied whole-array candidate columns. Call only
    // before native preparation; scripts/GC are forbidden while a token is ready.
    // <=128 fields/16 owners/16384 combined values. Missing hook fails closed.
    // Record policy: <=16 complete collections/16384 cells/1 MiB values.
    // One VM row per reflected column, with separate schema/field/column names,
    // kind (0 int, 1 float, 2 bool, 3 ResRef), extent and four offset/count cuts.
    // Before/after buffers are copied; missing hook fails closed. Invoke before
    // native preparation, never while a prepared token retains native storage.
    // Forward edits may select a stricter complete profile policy; retained history
    // uses structural validation. This mode is host-owned, never a wire flag.
    bool profile_validate_record_assignments(const PropsetRecordBindings& bindings,
        std::span<const PropsetRecordAssignment> input, String& error,
        ProfileValidationStatus* outcome = nullptr, bool forward_edit = false);
    bool profile_validate_array_assignments(const PropsetFieldBindings& bindings,
        const PropsetSnapshot& before, const PropsetSnapshot& after, String& error,
        ProfileValidationStatus* outcome = nullptr);
    // Optional policy, called before native preparation. Borrowed packed columns
    // are copied into rooted VM arrays for this synchronous call. At most 16384
    // rows, 128 owner/field pairs and 16 owners; malformed inputs always reject.
    // Missing hook accepts structurally valid candidates; grants/CAS remain native.
    bool profile_validate_primitive_assignments(const PropsetFieldBindings& bindings,
        std::span<const ProfilePrimitiveCandidate> rows, ProfilePrimitiveValues before,
        ProfilePrimitiveValues after, String& error, ProfileValidationStatus* outcome = nullptr);
    // Optional derived records over copied candidates. Only write-row owners may
    // be selected; owned output remains unchanged on error.
    bool profile_prepare_primitive_assignments(const PropsetFieldBindings& bindings,
        std::span<const ProfilePrimitiveCandidate> rows, ProfilePrimitiveValues before,
        ProfilePrimitiveValues after, std::vector<ProfileRecordCandidate>& output,
        String& error, ProfileValidationStatus* outcome = nullptr);
    // Sorted unique prepared rows, <=16384 cells / <=16 owners. Selected profile
    // validates owned value columns; missing/failed policy rejects, no writes.
    // Removal context: <=128 sorted unique live handles, supplied only after
    // coordinated removal preparation; borrowed for this synchronous call.
    bool profile_validate_tile_rows(std::span<const AreaTileFieldRow> input, String& error,
        ProfileValidationStatus* outcome = nullptr, std::span<const ObjectHandle> removed_objects = {});
    // One Area context for <=128 unique insertion roots and <=16384 prepared
    // candidate tile rows. Missing policy fails closed; no mutation or grants.
    bool profile_validate_area_insertions(ObjectHandle area, std::span<const ObjectHandle> objects,
        std::span<const AreaTileFieldRow> tiles, String& error, ProfileValidationStatus* outcome = nullptr);
    // Ordered, aligned <=128 unique source/copy roots. Caller authorizes sources
    // and owns detached copies. Policy may mutate copies; discard all on failure.
    // No membership or publication. Missing policy fails closed.
    bool profile_prepare_area_duplicates(ObjectHandle area, std::span<const ObjectHandle> sources,
        std::span<const ObjectHandle> copies, String& error, ProfileValidationStatus* outcome = nullptr);
    // 0..128 unique detached roots, finite requested poses and positive scales.
    // Selected policy may mutate roots; caller discards the batch on failure.
    // VM columns: owners, then nine floats/row (position, orientation, scale).
    // No membership, grant or durable publication. Missing policy fails closed.
    bool profile_prepare_area_placements(ObjectHandle area, std::span<const ObjectSpatialState> poses,
        String& error, ProfileValidationStatus* outcome = nullptr);
    std::span<const ProfileTextSource> profile_text_sources() const noexcept { return profile_text_sources_; }

    // Optional rule_catalogues hook: <=16 exports/providers, <=64 fields each,
    // <=1 MiB owned metadata. Validate all declarations/signatures/field names
    // before executing each distinct zero-argument record-array provider once.
    // Both outputs publish atomically. The caller's same-Runtime, active LIFO
    // root scope retains temporary/result Values until capture is complete;
    // sources are VM borrows and must not outlive it. No network/host admission.
    bool profile_rule_catalogues(std::vector<ProfileCatalogueExport>& exports,
        std::vector<Value>& sources, ScopedRoots& roots, String& error);

    // Optional typed information declarations. <=256 views, <=64 flat fields,
    // 0..2 named integer arguments, <=1 MiB owned metadata. No provider executes.
    bool profile_record_views(std::vector<ProfileRecordView>& output, String& error);
    // Startup-validated declarations; borrowed until this Runtime is destroyed.
    std::span<const ProfileResourcePreparation> profile_resource_preparations() const noexcept { return profile_resource_preparations_; }
    // 1..4 unique destinations, 1..4 trusted host-resolved sources. Nonempty
    // contiguous ranges cover all sources. Complete before/after output owns
    // <=1 MiB and <=16384 cells; failure preserves output. No resource loading,
    // peer admission, mutation permission, durable commit or source ownership.
    bool prepare_profile_resource_records(std::span<const ProfileResourceSelection> selections,
        std::span<const ObjectHandle> sources, std::vector<ProfileRecordCandidate>& output, String& error);
    // <=16 distinct live owner/view/audience/argument selections. Validate the
    // entire batch first; invoke each provider once with aligned owner/argument
    // arrays, an optional third host-parent array and optional fourth outermost
    // container-root array. Context is invalid or exact live non-self handles;
    // nonempty roots require parents. The host supplies ownership/admission.
    // Input-ordered declarations and <=65536-row source arrays publish
    // atomically. The caller's same-Runtime root scope retains source Values
    // through immediate record-page capture; no borrow may outlive it. Host
    // scope/permission/sequence admission remains separate from these checks.
    bool profile_record_sources(std::span<const ProfileRecordSelection> input,
        std::vector<ProfileRecordView>& exports, std::vector<Value>& sources,
        ScopedRoots& roots, String& error);

    // Complete bounded numeric class states; native handles are checked only
    // during capture. Local rule lookup takes IDs alone, including duplicates.
    // See CreatureClasses for batch/text bounds. Atomic owned outputs; neither
    // path acquires a catalogue or constructs other character surfaces.
    bool profile_creature_classes(std::span<const ObjectHandle> input,
        std::span<CreatureClassState> output, String& error);
    bool profile_class_rules(std::span<const int32_t> input,
        std::span<CreatureClassRule> output, String& error);

    // Owner-thread selected-object projection. See ObjectInspection for bounds;
    // caller pins live objects/resources and owns admission. Missing hooks and
    // invalid results preserve every output. No VM or native borrow escapes.
    bool profile_object_inspections(std::span<const ObjectInspectionSelection> input,
        std::span<ObjectInspection> output, String& error);
    // Same bounded, owned rows selected by profile view name/audience. Host must
    // admit declared names, native scopes and generations before this call.
    // Optional hook; unsupported/malformed results preserve the whole batch.
    bool profile_information(std::span<const NamedInspectionSelection> input,
        std::span<NamedInspection> output, String& error);
    // Same owner/admission contract; bounded collection pages, no recursive
    // item graphs. Output retains the exact request, total and ordered members.
    bool profile_object_lists(std::span<const ObjectListSelection> input,
        std::span<ObjectListPage> output, String& error);

    // <=4096 appearance/variant pairs, no native-object lookup. Copies ordered
    // candidates and assembly policy within 16 MiB. Invalid appearances carry
    // row errors; missing hooks/malformed results reject the entire batch.
    bool profile_creature_models(std::span<const CreatureModelSelection> input,
        std::span<CreatureModelDisplay> output, String& error);

    // <=4096 metadata rows. Uses: 0 skip, 1 include, 2 first visible nonempty,
    // 3 first visible (even if empty) per object. Helpers own names/scales/source use.
    // Nonempty calls require their hook; malformed output rejects atomically.
    bool profile_model_uses(std::span<const SceneModelSelection> input,
        std::span<int32_t> output, String& error);
    bool profile_toolset_models(std::span<const ToolsetModelSelection> input,
        std::span<ToolsetModelDisplay> output, String& error);

    const CreatureAnimationSet& profile_creature_animations() const noexcept { return creature_animations_; }
    // Optional selected-profile startup hints. Owns/canonicalizes/deduplicates
    // names in declaration order; absent hook means empty. Same 4096-row/16-MiB
    // display bounds, names 1..Resref::maximum_size. Invalid results preserve
    // output. No resource lookup, cache publication or VM borrow escapes.
    bool profile_startup_models(Vector<String>& output, String& error);

    /// Executes the selected package's validated qualifier matcher.
    bool profile_match_qualifier(ObjectHandle object, int32_t type,
        int32_t subtype, int32_t match, int32_t value);

    /// Prepares native component rows for a batch of items through the selected
    /// profile's optional `prepare_items(array!(object)): bool` hook.
    [[nodiscard]] bool profile_prepare_items(
        std::span<const ObjectHandle> items,
        String& diagnostic);

    // Selected-profile gameplay & simulation hooks (optional on minimal profiles).
    /// Returns the active profile module name when it defines this optional hook.
    StringView profile_module_for_hook(StringView function) const;
    bool profile_has_equipment_hooks() const noexcept;
    bool profile_equip_item(ObjectHandle creature, ObjectHandle item, int32_t slot, bool& out_applied);
    bool profile_unequip_item(ObjectHandle creature, int32_t slot, ObjectHandle& out_removed);
    bool profile_can_equip_items_for_authoring(std::span<const ObjectHandle> items,
        std::span<const int32_t> slots, std::span<uint8_t> out_allowed);
    bool profile_publish_equipment_changes(ObjectHandle creature,
        std::span<const EquipmentChange> changes, bool reverse = false,
        std::string* out_error = nullptr);

    bool profile_has_ability_policy_hook() const noexcept;
    bool profile_resolve_ability_policy(ObjectHandle actor, int32_t domain, int32_t ability,
        int32_t source, int32_t modifier, ProfileAbilityPolicy& out_policy);
    bool profile_begin_ability(ObjectHandle area, ObjectHandle actor, int32_t domain,
        int32_t ability, int32_t source, int32_t modifier, uint8_t flags,
        ProfileAbilityBeginResult& out_begin);
    bool profile_has_continue_ability_hook() const noexcept;
    std::optional<bool> profile_continue_ability(ObjectHandle area, ObjectHandle actor,
        int32_t domain, int32_t ability, int32_t source, int32_t modifier, uint8_t flags,
        int32_t damage_taken, std::span<const int32_t, 4> context);
    bool profile_complete_ability(ObjectHandle area, ObjectHandle actor,
        int32_t domain, int32_t ability, int32_t source, int32_t modifier,
        ObjectHandle target, bool has_point, glm::vec3 point, float aoe_radius,
        uint8_t flags, std::span<const int32_t, 4> context,
        ProfileAbilityImpactResult& out_result);

    // Batch propset script discovery using startup-validated profile descriptor metadata.
    // Zero per-tick schema lookups or VM calls; missing descriptor produces empty Resrefs.
    bool profile_object_scripts(ObjectScriptSlot slot,
        std::span<const ObjectHandle> objects,
        std::span<Resref> out_scripts);
    bool profile_creature_heartbeats(std::span<const ObjectHandle> actors,
        std::span<Resref> out_scripts);
    bool profile_trigger_scripts(std::span<const ObjectHandle> triggers,
        std::span<Resref> out_on_enter,
        std::span<Resref> out_on_exit,
        std::span<Resref> out_on_heartbeat);

    // RAII stack-scoped read-only key/value parameters (e.g. Dialog condition/action params).
    // Borrowed span must remain alive for the scope duration; zero heap allocation.
    struct ScopedScriptParams {
        Runtime& runtime;
        std::span<const std::pair<String, String>> previous;

        ScopedScriptParams(Runtime& rt, std::span<const std::pair<String, String>> params) noexcept
            : runtime(rt)
            , previous(rt.active_script_params_)
        {
            rt.active_script_params_ = params;
        }
        ~ScopedScriptParams() noexcept { runtime.active_script_params_ = previous; }
        ScopedScriptParams(const ScopedScriptParams&) = delete;
        ScopedScriptParams& operator=(const ScopedScriptParams&) = delete;
    };

    [[nodiscard]] StringView get_script_param(StringView key) const noexcept;

    [[nodiscard]] const JournalScriptHooks& journal_script_hooks() const noexcept
    {
        return journal_script_hooks_;
    }
    JournalScriptHooks set_journal_script_hooks(JournalScriptHooks hooks) noexcept
    {
        JournalScriptHooks prev = journal_script_hooks_;
        journal_script_hooks_ = hooks;
        return prev;
    }
    // Opt-in profile rule: distinct valid factions are enemies. Unknown = -1.
    void profile_enemy_factions(std::span<const ObjectHandle> actors, std::span<int32_t> out);
    // Batch door open-state discovery using startup-validated door_state_propset.
    // Missing propset or out-of-range values produce -1; valid states are 0..2.
    bool profile_door_open_states(std::span<const ObjectHandle> doors,
        std::span<int32_t> out_states);
    // Batch interaction capability bitmask (nw::object_interact_*) using startup-
    // validated door/placeable propsets. Out-of-range/missing propsets produce 0
    // for placeables and type-based defaults for doors/items/creatures.
    bool profile_object_interaction_flags(std::span<const ObjectHandle> objects,
        std::span<uint8_t> out_flags);
    // Batch door hook-type projection through optional selected-profile hooks
    // `door_hook_type(Door): int` and `door_hook_type_for_appearance(int): int`.
    // Unavailable or invalid rows produce -2; valid hook types are >= -1.
    bool profile_door_hook_types(std::span<const ObjectHandle> doors,
        std::span<int32_t> out_types);
    bool profile_door_hook_types_for_appearances(std::span<const int32_t> appearances,
        std::span<int32_t> out_types);
    // Batch cursor resource resolution through optional selected-profile hook
    // `cursor_resource(string): string`. Missing hook or unmapped roles write
    // empty strings so callers fall back cleanly to built-in client icons.
    bool profile_cursor_resources(std::span<const std::string_view> roles,
        std::span<std::string> out_resources);
    // Optional selected-profile CAS mutation for sound radius editing
    // (`replace_sound_radius(Sound, float, float): bool`).
    [[nodiscard]] bool profile_replace_sound_radius(ObjectHandle sound,
        float expected, float replacement);

    /// Resets VM error state for fresh execution
    void reset_error();
    void fail(StringView msg);

    /// Evicts all user-authored modules from the cache (keeping core.*)
    void evict_user_modules();

    /// Evicts one module without disturbing unrelated cached modules.
    /// References from retained bytecode are invalidated and resolve again if
    /// the module is subsequently reloaded.
    bool evict_module(StringView module_name);

    /// Evicts the named modules and their cached transitive dependents.
    void evict_modules(std::span<const StringView> module_names);

    /// Clears the user cache and resets line offset tracking
    void clear_user_cache();

    /// Gets or compiles bytecode for a script
    BytecodeModule* get_or_compile_module(Script* script);

    // -- Type System ---------------------------------------------------------

    /// Accessors for cached primitive type IDs
    TypeID void_type() const { return void_id_; }
    TypeID int_type() const { return int_id_; }
    TypeID float_type() const { return float_id_; }
    TypeID string_type() const { return string_id_; }
    TypeID bool_type() const { return bool_id_; }
    TypeID any_type() const { return any_id_; }
    TypeID vec3_type() const { return vec3_id_; }
    TypeID object_type() const { return object_id_; }
    TypeID any_array_type() const { return any_array_id_; }
    TypeID any_map_type() const { return any_map_id_; }

    TypeID register_object_subtype(StringView name, nw::ObjectType tag);
    bool is_object_subtype(TypeID type) const;
    bool is_object_like_type(TypeID type) const;
    std::optional<nw::ObjectType> object_subtype_tag(TypeID type) const;
    TypeID object_subtype_for_tag(nw::ObjectType tag) const;
    bool is_native_value_type(TypeID type) const;

    /// Registers a type in the runtime type table
    /// @param name Fully-qualified type name (e.g., "core.creature.attack.AttackResult")
    /// @param type The type definition
    /// @return The TypeID for the registered type
    TypeID register_type(StringView name, Type type);

    /// Gets a type by ID
    /// @return The type definition, or nullptr if not found
    const Type* get_type(TypeID id) const;

    /// Gets a type by fully-qualified name
    /// @return The type definition, or nullptr if not found
    const Type* get_type(StringView name) const;

    /// Gets the struct definition for a struct, alias, or newtype ID.
    /// @return The struct definition, or nullptr if the type does not resolve to a struct
    const StructDef* get_struct_def(TypeID id) const;

    /// Gets the type ID for a fully-qualified name
    /// @param name The type name
    /// @param define If true, creates a new type ID if not found
    /// @return The TypeID, or invalid TypeID if not found and define=false
    TypeID type_id(StringView name, bool define = false);

    /// Gets the name for a type ID
    /// @return The type name, or "<unknown>" if invalid
    StringView type_name(TypeID id) const;

    // -- Type Metadata -------------------------------------------------------

    /// Gets the initialization mode for a type
    /// @param id The type ID
    /// @return The init mode (inferred from type kind if no custom metadata set)
    BraceInitType get_init_mode(TypeID id) const;

    /// Sets custom metadata for a type
    /// @param id The type ID
    /// @param metadata The metadata to set
    void set_type_metadata(TypeID id, TypeMetadata metadata);

    /// Gets metadata for a type
    /// @param id The type ID
    /// @return Pointer to metadata, or nullptr if no custom metadata set
    const TypeMetadata* get_type_metadata(TypeID id) const;

    // -- Operator Alias Metadata ---------------------------------------------

    struct OperatorAliasInfo {
        bool has_eq = false;            ///< Any eq (explicit or default structural)
        bool has_hash = false;          ///< Any hash (explicit or default structural)
        bool has_lt = false;            ///< Any lt (explicit or default structural)
        bool has_explicit_eq = false;   ///< From [[operator(eq)]]
        bool has_explicit_hash = false; ///< From [[operator(hash)]]
        bool has_explicit_lt = false;   ///< From [[operator(lt)]]
    };

    /// Records operator alias metadata for a type.
    /// @param is_explicit  true for [[operator(...)]] annotations, false for synthesized defaults
    void register_operator_alias_info(TypeID type_id, StringView op_name, bool is_explicit = true);

    /// Gets operator alias metadata for a type
    OperatorAliasInfo get_operator_alias_info(TypeID type_id) const;

    /// Registers default structural eq/lt/hash for all eligible struct types.
    /// Must be called after all explicit [[operator(...)]] aliases are registered
    /// and before validation. Skips types that already have explicit operators.
    void register_default_struct_operators();

    /// Returns true if a type supports equality comparison against itself.
    bool supports_equality_type(TypeID type) const;

    /// Returns true if a type has a hash implementation.
    bool supports_hash_type(TypeID type) const;

    /// Returns true if a type is valid as a map key.
    /// Policy: int/string plus newtypes/aliases whose underlying type is int/string.
    bool supports_map_key_type(TypeID type) const;

    // -- Type Checking -------------------------------------------------------

    /// Checks if a binary operator can be applied to two types
    /// @return The result type, or invalid_type_id if operation is not valid
    TypeID type_check_binary_op(Token op, TypeID lhs, TypeID rhs) const;

    /// Checks if rhs type can be implicitly converted to lhs type
    bool is_type_convertible(TypeID lhs, TypeID rhs) const;

    // -- Operator Registry ---------------------------------------------------

    /// Registers a binary operator overload
    /// @param op Operator token type
    /// @param lhs Left-hand side type
    /// @param rhs Right-hand side type
    /// @param result Result type
    /// @param executor Function to execute the operation
    void register_binary_op(TokenType op, TypeID lhs, TypeID rhs, TypeID result, BinaryOpExecutor executor);

    /// Registers a unary operator overload
    /// @param op Operator token type
    /// @param operand Operand type
    /// @param result Result type
    /// @param executor Function to execute the operation
    void register_unary_op(TokenType op, TypeID operand, TypeID result, UnaryOpExecutor executor);

    /// Registers a script-defined binary operator
    /// @param op Operator token type (or INVALID for special operators like "str")
    /// @param lhs Left-hand side type
    /// @param rhs Right-hand side type
    /// @param result Result type
    /// @param module_path Module containing the operator function
    /// @param function_name Name of the operator function
    void register_script_binary_op(TokenType op, TypeID lhs, TypeID rhs, TypeID result,
        StringView module_path, StringView function_name);

    /// Registers a script-defined unary operator
    /// @param op Operator token type (or INVALID for special operators like "str")
    /// @param operand Operand type
    /// @param result Result type
    /// @param module_path Module containing the operator function
    /// @param function_name Name of the operator function
    void register_script_unary_op(TokenType op, TypeID operand, TypeID result,
        StringView module_path, StringView function_name);

    /// Registers a str operator for a type
    void register_str_op(TypeID operand, StringView module_path, StringView function_name);

    /// Registers a hash operator for a type (script-defined)
    void register_hash_op(TypeID operand, StringView module_path, StringView function_name);

    /// Registers a native hash operator for a type (e.g. default structural hash)
    void register_native_hash_op(TypeID operand, std::function<Value(const Value&)> executor);

    /// Looks up a script-defined binary operator
    const ScriptFunctionRef* find_script_binary_op(TokenType op, TypeID lhs, TypeID rhs) const;

    /// Looks up a script-defined unary operator
    const ScriptFunctionRef* find_script_unary_op(TokenType op, TypeID operand) const;

    /// Looks up a str operator for a type
    const ScriptFunctionRef* find_str_op(TypeID type) const;

    /// Looks up the script-defined hash operator for a type (null if native-only)
    const ScriptFunctionRef* find_hash_op(TypeID type) const;

    /// Returns true if any hash operator (native or script) is registered for a type
    bool has_hash_op(TypeID type) const;

    /// Executes a binary operation on two Values using registered operators
    /// @return Result value, or Value with invalid_type_id on failure
    Value execute_binary_op(TokenType op, const Value& lhs, const Value& rhs);

    /// Executes a unary operation on a Value using registered operators
    /// @return Result value, or Value with invalid_type_id on failure
    Value execute_unary_op(TokenType op, const Value& val);

    /// Executes a str operator on a Value
    Value execute_str_op(const Value& val);

    /// Executes a hash operator on a Value
    Value execute_hash_op(const Value& val);

    // -- Module System -------------------------------------------------------

    /// Creates a builder for registering a C++/internal module
    ModuleBuilder module(StringView path);

    /// Optional module lookups may suppress missing resource diagnostics.
    /// Parse and compilation errors are always reported.
    Script* load_module(StringView path, bool report_missing = true);

    /// Loads a module from source code
    Script* load_module_from_source(StringView path, StringView source);

    /// Gets a cached module, or loads it if not cached
    Script* get_module(StringView path);

    // Owner-thread, read-only capture of already verified compiled source/import
    // closures. <=4096 roots/modules, <=65536 edges, <=1 MiB owned metadata.
    // Names require 1..256 bytes without NUL. No load/compile/execute on a miss.
    // Rejects after any module eviction until Runtime replacement; output is
    // atomic and owned, records this instant only, and proves no rule semantics.
    bool describe_script_sources(std::span<const StringView> roots,
        ScriptSources& output, std::string& error) const;

    /// Converts a filesystem path to a module name
    /// @param filepath Path like "core/math/vector.smalls"
    /// @param base_path Base path to make the filepath relative to (empty = use as-is)
    /// @return Module name like "core.math.vector", or empty string on failure
    String path_to_module_name(const std::filesystem::path& filepath,
        const std::filesystem::path& base_path = {}) const;

    /// Converts a module name to a filesystem path
    /// @param module_name Module name like "core.math.vector"
    /// @param extension File extension to append (default: ".smalls")
    /// @return Filesystem path like "core/math/vector.smalls"
    std::filesystem::path module_name_to_path(StringView module_name,
        StringView extension = ".smalls") const;

    /// Adds a path to the module search path
    void add_module_path(const std::filesystem::path& path);

    /// Gets the list of module search paths
    const Vector<std::filesystem::path>& module_paths() const { return module_paths_; }

    /// Resolves and retains exactly one selected package directory from the
    /// configured module paths for this runtime generation.
    const std::filesystem::path& select_package_directory(StringView package_root);

    /// Gets the package directory selected during service preflight.
    const std::filesystem::path& selected_package_directory() const noexcept
    {
        return selected_package_directory_;
    }

    /// Core prelude module (loaded once if available)
    Script* core_prelude();
    Script* core_test();

    // -- Generic Function Instantiation --------------------------------------

    struct GenericInstantiation {
        String mangled_name;
        uint32_t func_idx = UINT32_MAX; // index in defining script module, if script function
        bool is_native = false;
    };

    /// Ensures a specialized instantiation exists in the defining module.
    /// For script generics, compiles the specialized function into the defining module.
    /// For native generics, requires a native specialization registered under the mangled name.
    /// If defining_module is non-null, instantiates into that module.
    std::optional<GenericInstantiation> ensure_generic_instantiation(
        Script* defining_script,
        BytecodeModule* defining_module,
        FunctionDefinition* generic_func,
        const Vector<TypeID>& type_args,
        String* error_out = nullptr);

    std::optional<GenericInstantiation> ensure_generic_instantiation_by_name(
        Script* defining_script,
        BytecodeModule* defining_module,
        StringView generic_name,
        const Vector<TypeID>& type_args,
        String* error_out = nullptr);

    bool materialize_generic_function_definition(
        Script* defining_script,
        StringView function_name,
        std::unique_ptr<Script>& template_holder,
        const FunctionDefinition*& out_function,
        String* error_out = nullptr);

    // -- Generic Type Instantiation -------------------------------------------

    /// Gets or creates an instantiated version of a generic type (sum type or struct)
    /// @param generic_type_id The TypeID of the generic type definition
    /// @param type_args Concrete types to substitute for type parameters
    /// @return TypeID of the instantiated type, or invalid_type_id on failure
    TypeID get_or_instantiate_type(TypeID generic_type_id, const Vector<TypeID>& type_args);

    /// Sets the diagnostic context (for LSP or custom diagnostic handling)
    void set_diagnostic_context(Context* ctx) { diagnostic_context_ = ctx; }

    /// Gets the current diagnostic context
    Context* diagnostic_context() const { return diagnostic_context_; }

    /// Sets runtime diagnostic configuration
    void set_diagnostic_config(const DiagnosticConfig& config)
    {
        diagnostic_config_ = config;
        if (diagnostic_context_) {
            diagnostic_context_->config = config;
        }
    }

    /// Gets runtime diagnostic configuration
    const DiagnosticConfig& diagnostic_config() const { return diagnostic_config_; }

    /// Get a source line for a module
    /// @param module_name Module path (e.g., "core.math")
    /// @param line 1-based line index
    /// @param out_line Output view of the line
    /// @return true if the line could be resolved
    bool get_source_line(StringView module_name, size_t line, StringView& out_line);

    // -- Native Module Interfaces --------------------------------------------

    /// Gets all registered native module interfaces
    const Vector<ModuleInterface>& native_interfaces() const { return native_interfaces_; }

    /// Gets the native module interface for a given module path
    /// @param module_path Module path (e.g., "core.combat")
    /// @return Pointer to the module interface, or nullptr if no native module with this name
    const ModuleInterface* get_native_module(StringView module_path) const;

    /// Registers a native module interface (used for .smalli generation)
    void register_native_interface(ModuleInterface interface)
    {
        native_interfaces_.push_back(std::move(interface));
    }

    // -- Native Function Registry --------------------------------------------

    /// Registers a native function and returns its index
    uint32_t register_native_function(NativeFunction func);

    /// Gets a registered native function by index
    const NativeFunction* get_native_function(uint32_t index) const;

    /// Finds a native function by name
    /// @return index or UINT32_MAX if not found
    uint32_t find_native_function(StringView name) const;

    /// Binds the resolved script return type for native functions whose C++
    /// signature uses a wildcard return type such as TypedHandle.
    void bind_native_function_return_type(StringView qualified_name, TypeID return_type);

    // -- External Function Registry ------------------------------------------

    /// Registers an external function (native or cross-module script)
    /// @return index into external_functions_
    uint32_t register_external_function(ExternalFunction func);

    /// Gets an external function by index
    const ExternalFunction* get_external_function(uint32_t index) const;

    /// Finds an external function by qualified name
    /// @return index or UINT32_MAX if not found
    uint32_t find_external_function(StringView qualified_name) const;

    // -- Core Test State ------------------------------------------------------

    void record_test_result(StringView name, bool passed);
    void reset_test_state();
    void report_test_summary();
    uint32_t test_count() const { return test_count_; }
    uint32_t test_failures() const { return test_failures_; }
    void set_script_tests_enabled(bool enabled) noexcept;
    bool script_tests_enabled() const noexcept { return script_tests_enabled_; }
    std::span<const ScriptTest> module_tests(Script* script);
    std::span<const ScriptTest> module_tests(const BytecodeModule* module) const noexcept;
    const ScriptTest* module_test(Script* script, StringView name);
    ExecutionResult execute_test(const ScriptTest& test, uint64_t gas_limit = default_gas_limit);
    ExecutionResult execute_test(Script* script, StringView name, uint64_t gas_limit = default_gas_limit);
    Vector<ExecutionResult> execute_tests(Script* script, uint64_t gas_limit = default_gas_limit);

    // -- Handle System -------------------------------------------------------

    /// Registers a handle type with the runtime
    /// @param name Type name for scripts (e.g., "Effect")
    /// @param runtime_type Runtime object type id (e.g., RuntimeObjectPool::TYPE_EFFECT)
    /// @return The TypeID for the registered handle type
    TypeID add_handle_type(StringView name, uint8_t runtime_type);

    /// Allocates a typed handle on the VM heap
    /// @param type_id The type ID for the handle
    /// @return HeapPtr to allocated handle, or HeapPtr{0} on failure
    /// Layout: [ObjectHeader | TypedHandle]
    HeapPtr alloc_handle(TypeID type_id);

    /// Gets a typed handle pointer from a heap pointer
    /// @param ptr Heap pointer to handle
    /// @return Pointer to typed handle, or nullptr if invalid
    TypedHandle* get_handle(HeapPtr ptr);
    const TypedHandle* get_handle(HeapPtr ptr) const;

    /// Gets or creates the heap cell for a typed handle and sets ownership.
    HeapPtr intern_handle(TypedHandle value, OwnershipMode mode, bool force_mode = false);

    /// Registers a handle in the registry (low-level; prefer intern_handle)
    /// @param h Typed handle
    /// @param vm_value HeapPtr to the Value on VM heap
    /// @param mode Ownership mode
    void register_handle(TypedHandle h, HeapPtr vm_value, OwnershipMode mode);

    /// Looks up a handle in the registry (low-level; prefer intern_handle)
    /// @param h Typed handle
    /// @return HeapPtr to the handle, or HeapPtr{0} if not found
    HeapPtr lookup_handle(TypedHandle h) const;

    /// Updates ownership for a registered handle (low-level; prefer intern_handle)
    /// @param h Typed handle
    /// @param mode New ownership mode
    /// @return true if updated, false if handle not registered
    bool set_handle_ownership(TypedHandle h, OwnershipMode mode);

    /// Unregisters a TypedHandle-based engine object when it is destroyed.
    /// Writes TypedHandle{} (invalid) into the GC cell so any script HeapPtrs
    /// get an immediately-invalid handle on next dereference, then removes the
    /// registry entry so the cell becomes unreachable and is collected at the
    /// next sweep once no script references remain.
    /// Call this wherever ENGINE_OWNED TypedHandle objects are destroyed.
    /// @param h Typed handle being destroyed
    void unregister_handle(TypedHandle h);

    /// Gets ownership for a registered handle.
    /// @param h Typed handle
    /// @return Ownership mode if registered, std::nullopt otherwise
    std::optional<OwnershipMode> handle_ownership(TypedHandle h) const;

    /// Checks if a TypeID corresponds to a registered handle type
    /// @param tid TypeID to check
    /// @return true if tid is a handle type
    bool is_handle_type(TypeID tid) const;

    /// Enumerate ENGINE_OWNED/BORROWED handle heap cells as GC roots.
    /// VM_OWNED handles are intentionally excluded so they can be collected.
    /// @param visitor Root visitor callback
    /// @param young_only When true, skip prune and skip old-generation cells
    ///                   (generation != 0) — correct for minor GC cycles where
    ///                   write barriers already handle the old→young case.
    void enumerate_handle_roots(GCRootVisitor& visitor, bool young_only = false);

    /// Prunes stale entries from the global handle registry.
    /// Removes entries whose heap cell is null, dead, wrong-type, or mismatched.
    /// @return number of entries removed
    size_t prune_stale_handle_registry();

    /// Clears all non-VM-owned entries from the global handle registry.
    /// Intended for benchmark/test isolation where engine-owned handle roots from
    /// previous runs would otherwise dominate GC root scanning costs.
    /// @return number of entries removed
    size_t clear_non_vm_owned_handle_registry();

    /// Returns true when ptr is the registry-backed cell for a non-VM-owned
    /// handle and must not be collected.
    bool is_non_vm_owned_handle_cell(HeapPtr ptr) const;

    /// Registers a finalizer callback for a script handle type.
    /// The callback is invoked when a VM_OWNED handle heap cell is finalized.
    void register_handle_destructor(TypeID handle_type, std::function<void(TypedHandle, HeapPtr)> destructor);

    /// Checks if a registered C++ type is compatible with a declared script type
    /// Handles wildcard types (any_array, any_map) and handle type placeholders
    /// @param cpp_type TypeID from C++ native function registration
    /// @param script_type TypeID from script [[native]] declaration
    /// @return true if types are compatible
    bool native_types_compatible(TypeID cpp_type, TypeID script_type) const;

    // Global handle registry (TypedHandle -> Entry)
    absl::flat_hash_map<TypedHandle, HandleEntry> global_handle_registry_;

    // Handle destructors (TypeID -> Destructor)
    absl::flat_hash_map<TypeID, std::function<void(TypedHandle, HeapPtr)>> handle_destructors_;

    // Script handle type IDs by runtime type (TypedHandle.type)
    std::array<TypeID, 256> handle_type_to_typeid_{};

    // Propset pools and metadata
    std::unique_ptr<PropsetPoolManager> propsets_;

    // Runtime object pool for unmanaged arrays and other engine-managed objects
    nw::RuntimeObjectPool object_pool_;

public:
    /// Access the runtime object pool for allocating unmanaged arrays
    nw::RuntimeObjectPool& object_pool() { return object_pool_; }
    const nw::RuntimeObjectPool& object_pool() const { return object_pool_; }

    // -- Tuple Types ---------------------------------------------------------

    /// Register or lookup a tuple type by its element types
    /// @param element_types Vector of TypeIDs for tuple elements
    /// @return TypeID for the tuple type (reuses existing if structurally equal)
    TypeID register_tuple_type(const Vector<TypeID>& element_types);

    /// Get the number of elements in a tuple type
    /// @param tuple_type TypeID of a tuple type
    /// @return Number of elements, or 0 if not a tuple type
    size_t get_tuple_element_count(TypeID tuple_type) const;

    /// Get the type of an element at a specific index in a tuple
    /// @param tuple_type TypeID of a tuple type
    /// @param index Zero-based element index
    /// @return TypeID of the element, or invalid_type_id if out of bounds or not a tuple
    TypeID get_tuple_element_type(TypeID tuple_type, size_t index) const;

    // -- Function Types ------------------------------------------------------

    /// Register or lookup a function type by its signature
    /// @param param_types Vector of TypeIDs for function parameters
    /// @param return_type Return type (invalid_type_id for void)
    /// @return TypeID for the function type (reuses existing if structurally equal)
    TypeID register_function_type(const Vector<TypeID>& param_types, TypeID return_type);

    /// Get the number of parameters in a function type
    size_t get_function_param_count(TypeID func_type) const;

    /// Get a parameter type at a specific index
    TypeID get_function_param_type(TypeID func_type, size_t index) const;

    /// Get the return type of a function type
    TypeID get_function_return_type(TypeID func_type) const;

    // -- Closures ------------------------------------------------------------

    /// Allocate a closure on the script heap
    HeapPtr alloc_closure(TypeID func_type, const CompiledFunction* func, BytecodeModule* module, size_t upvalue_count);

    /// Get a closure from a heap pointer
    Closure* get_closure(HeapPtr ptr) const;

    /// Allocate an upvalue on the script heap
    Upvalue* alloc_upvalue();

    // -- Script Heap ---------------------------------------------------------

    /// Allocate a string on the script heap
    HeapPtr alloc_string(StringView str);

    /// Allocate a string view referencing existing backing data
    HeapPtr alloc_string_view(HeapPtr backing, uint32_t offset, uint32_t length);

    // <=128 aligned rows, atomic output. Zero handles charge zero. Each string
    // charges its descriptor and entire backing allocation (shared backing is
    // conservatively counted per reference). Invalid heap references reject.
    bool measure_strings(std::span<const HeapPtr>, std::span<size_t>) const noexcept;

    /// Get raw string data pointer (including offset)
    const char* get_string_data(HeapPtr str_ptr) const;

    /// Get string length
    uint32_t get_string_length(HeapPtr str_ptr) const;

    /// Get string as StringView
    StringView get_string_view(HeapPtr str_ptr) const;

    /// Allocate a struct instance on the script heap
    HeapPtr alloc_struct(TypeID type_id);

    /// Allocate a tuple instance on the script heap
    HeapPtr alloc_tuple(TypeID type_id);

    /// Allocate a sum type instance on the script heap
    HeapPtr alloc_sum(TypeID type_id);

    /// Allocate and initialize a struct from a const struct literal expression
    /// @param expr The struct literal expression to evaluate
    /// @return HeapPtr to the allocated struct, or HeapPtr{0} on failure
    HeapPtr alloc_struct_literal(const BraceInitLiteral* expr);

    // -- Struct Field Access -------------------------------------------------

    /// Read a field value from a struct by index (for VM opcodes)
    /// @param struct_ptr Pointer to struct on heap
    /// @param struct_def The struct definition
    /// @param field_index Index of the field (0-based)
    /// @return The field value, or Value with invalid_type_id on failure
    Value read_struct_field_by_index(HeapPtr struct_ptr, const StructDef* struct_def, uint32_t field_index) const;

    /// Write a field value to a struct by index (for VM opcodes)
    /// @param value The value to write
    /// @return true on success, false on failure
    bool write_struct_field_by_index(HeapPtr struct_ptr, const StructDef* struct_def, uint32_t field_index, const Value& value);

    /// Read a field value from a struct by offset (for optimized VM opcodes)
    Value read_field_at_offset(HeapPtr struct_ptr, uint32_t offset, TypeID type_id) const;

    /// Reads a field from a struct Value, handling both heap and stack (value_type) storage
    Value read_struct_value_field(const Value& struct_val, const StructDef* def, uint32_t field_index);

    /// Copies a typed field from caller-owned inline struct storage without allocating.
    /// Returns false for null storage, an invalid field index, a type mismatch, or an
    /// out-of-bounds field layout; output is unchanged on failure. The caller owns
    /// the storage and must keep at least def->size bytes alive for the call.
    template <typename T>
    [[nodiscard]] bool read_struct_data_field(
        const void* struct_data, const StructDef* def, uint32_t field_index, T& output) const;

    /// Reads the variant tag from a sum Value, handling both heap and stack storage
    uint32_t read_sum_value_tag(const Value& sum_val, const SumDef* def);

    /// Reads the payload from a sum Value for a specific variant, handling both heap and stack storage
    Value read_sum_value_payload(const Value& sum_val, const SumDef* def, uint32_t variant_idx);

    /// Write a field value to a struct by offset (for optimized VM opcodes)
    bool write_field_at_offset(HeapPtr struct_ptr, uint32_t offset, TypeID type_id, const Value& value);

    /// Read a field value from a struct by name (for const eval, debugging)
    /// @param struct_ptr Pointer to struct on heap
    /// @param struct_type_id Type ID of the struct
    /// @param field_name Name of the field to read
    /// @return The field value, or Value with invalid_type_id on failure
    Value read_struct_field(HeapPtr struct_ptr, TypeID struct_type_id, StringView field_name) const;

    /// Write a field value to a struct by name (for const eval, debugging)
    /// @param struct_ptr Pointer to struct on heap
    /// @param struct_type_id Type ID of the struct
    /// @param field_name Name of the field to write
    /// @param value The value to write
    /// @return true on success, false on failure
    bool write_struct_field(HeapPtr struct_ptr, TypeID struct_type_id, StringView field_name, const Value& value);

    /// Read/write a field from any struct-like value, including propset refs.
    Value read_value_field_at_offset(const Value& struct_val, uint32_t offset, TypeID type_id);
    bool write_value_field_at_offset(const Value& struct_val, uint32_t offset, TypeID type_id, const Value& value);
    bool write_struct_value_field(const Value& struct_val, const StructDef* def, uint32_t field_index, const Value& value);

    /// Read or write an existing fixed or object-component integer propset array
    /// element. Writes never resize the field.
    bool read_propset_int_element(const Value& propset, uint32_t field_index,
        int32_t element_index, int32_t& output);
    bool write_propset_int_element(const Value& propset, uint32_t field_index,
        int32_t element_index, int32_t value);

    /// Replaces one existing object-component propset array as a single mutation.
    /// The complete input batch is validated and capacity is reserved before
    /// the live array is changed. Heap-backed values remain rooted through the
    /// copy, and a successful replacement marks the owning propset field dirty.
    bool replace_propset_component_array(
        const Value& propset, uint32_t field_index, std::span<const Value> values);

    /// Resolves any dynamic array representation accepted by the VM.
    [[nodiscard]] IArray* resolve_array(const Value& value) const;

    /// Materializes one inline component element as an ordinary VM value.
    [[nodiscard]] Value materialize_inline_value(const void* source, TypeID type_id);

    /// Initializes/copies a component-compatible value. Array descendants are
    /// object-owned component nodes rather than ScriptHeap allocations.
    [[nodiscard]] bool initialize_object_component_value(ObjectValueComponent& component,
        ObjectValueOwner owner, TypeID type_id, uint8_t* destination);
    [[nodiscard]] bool copy_value_to_object_component(ObjectValueComponent& component,
        ObjectValueOwner owner, TypeID type_id, const Value& value, uint8_t* destination);

    /// Marks the owning propset field after any nested component-array mutation.
    void mark_array_mutation(const Value& array_value);

    // -- Config Arrays -------------------------------------------------------

    /// Register one private structured data spec. Registered spec paths are
    /// authoritative over authored config entries.
    bool register_data_spec(DataSpec spec, String& diagnostic);

    /// Find the structured binding for one config path. Slash spelling is
    /// accepted here only because callers may be inspecting boundary input.
    const DataSpec* data_spec(StringView path) const;

    /// Retained bytes owned by a published spec-backed config array: VM heap
    /// allocations plus its contiguous out-of-heap value buffer.
    size_t data_spec_retained_vm_bytes(StringView path) const;

    /// Load all .smalls files from a directory path as an array!(T).
    /// Assembles entries using the [[index]] field. Caches permanently.
    Value load_config_array_value(StringView path, TypeID config_type);

    // Owner-thread observation of already published structured/script config inputs.
    // No load/execute; <=128 selections, 4096 resource/member rows, 1 MiB metadata.
    // Rejects missing/failed records, stale resource generations and cleared or
    // script-evicted runtimes. Atomic owned output; does not attest VM mutations.
    bool describe_config_sources(std::span<const ConfigSourceSelection> input,
        std::vector<DataSourceDescription>& output, std::string& error) const;

    // -- Propsets ------------------------------------------------------------

    bool is_propset_type(TypeID type_id) const;
    uint64_t propset_generation() const noexcept;
    Value find_propset_ref(TypeID propset_type, ObjectHandle obj);

    /// Owner-thread batch capture. No scripts, GC, or source mutation may run
    /// concurrently. Both operations leave output unchanged on failure.
    bool describe_propset_fields(std::span<const PropsetFieldRequest> input,
        PropsetFieldBindings& output, std::string& error);
    bool capture_propset_fields(const PropsetFieldBindings& bindings,
        std::span<const PropsetFieldSelection> input, PropsetSnapshot& output,
        std::string& error);
    /// <=16 persistent record-array bindings/pages, <=64 complete columns and
    /// <=128 rows/page. Numeric/bool/ResRef flat value records only; no native
    /// creation, dirty marking or VM execution. Reject absent/stale/unsupported
    /// storage atomically; captured pages own all values. Owner-thread only.
    bool describe_propset_records(std::span<const PropsetFieldRequest> input,
        PropsetRecordBindings& output, std::string& error);
    bool capture_propset_records(const PropsetRecordBindings& bindings,
        std::span<const PropsetFieldSelection> input, std::span<RecordPage> output, std::string& error);
    /// Complete owned record arrays, <=8192 aggregate cells and 1 MiB output.
    /// Same read-only lifetime and failure contract as capture_propset_records.
    bool capture_propset_record_arrays(const PropsetRecordBindings& bindings,
        std::span<const PropsetRecordTarget> input, std::span<RecordPage> output, std::string& error);
    /// <=16 unique complete record arrays, <=16384 before/after cells and 1 MiB
    /// native staging. Exact CAS; same exclusive interval/publication as primitive
    /// arrays. Failure preserves native fields, dirty flags and prior output.
    bool prepare_propset_record_arrays(const PropsetRecordBindings& bindings,
        std::span<const PropsetRecordAssignment> input, PreparedPropsetArrays& output,
        std::string& error, FieldEditFailure* failure = nullptr);
    /// Complete native layout/owner/value preflight without stores. Owns desired
    /// values and borrows destinations for the prepared token's exclusive interval.
    /// Failure preserves prior prepared output, native values and dirty flags.
    bool prepare_propset_fields(const PropsetFieldBindings& bindings,
        const PropsetSnapshot& expected, const PropsetSnapshot& desired,
        PreparedPropsetFields& prepared, std::string& error, FieldEditFailure* failure = nullptr);
    /// Nonempty indices select scalar/fixed elements in <=128 unique owner/field
    /// groups. Rows have first=0, count=selected cardinality; <=16384 indices are
    /// packed in row order, strictly increasing within each group. Unselected
    /// elements are neither read nor written. Empty indices use contiguous rows.
    bool prepare_propset_fields(const PropsetFieldBindings& bindings,
        const PropsetSnapshot& expected, const PropsetSnapshot& desired,
        std::span<const uint32_t> elements, PreparedPropsetFields& prepared, std::string& error, FieldEditFailure* failure = nullptr);
    /// Consumes once. Default/moved/consumed or wrong Runtime identity/generation
    /// rejects before destination access; no diagnostic allocation or recapture.
    /// A valid prepared token and unchanged exclusive interval guarantee success.
    bool publish_propset_fields(PreparedPropsetFields&& prepared) noexcept;
    /// <=128 unique whole dynamic primitive arrays across <=16 owners; combined
    /// before/after elements <=16384. Packed columns; first=0, total=count, empty
    /// arrays allowed. Failure preserves native state and prior prepared output.
    /// Same exclusive interval as prepare_propset_fields; grants no edit authority.
    bool prepare_propset_arrays(const PropsetFieldBindings& bindings,
        const PropsetSnapshot& expected, const PropsetSnapshot& desired,
        PreparedPropsetArrays& prepared, std::string& error, FieldEditFailure* failure = nullptr);
    /// Allocation-free buffer exchange in existing nodes, then dirty publication.
    /// Rejects wrong Runtime/generation and consumed tokens before destination access.
    bool publish_propset_arrays(PreparedPropsetArrays&& prepared) noexcept;
    /// Checked owner-thread primitive batch. Both snapshots must have matching,
    /// present nonempty selections and canonical packed columns. Compares exact
    /// current values/extents, then changes existing elements only. No scripts,
    /// GC, service/object replacement or array mutation may run concurrently.
    /// Failure preserves values and dirty flags; this grants no edit permission.
    bool apply_propset_fields(const PropsetFieldBindings& bindings,
        const PropsetSnapshot& expected, const PropsetSnapshot& desired,
        std::string& error);
    Value get_or_create_propset_ref(TypeID propset_type, ObjectHandle obj);
    void mark_propset_heap_mutation(HeapPtr ptr);
    void init_object_propsets(ObjectHandle obj);
    void free_object_propsets(ObjectHandle obj);
    void prime_propset_pools();
    void object_propset_types(ObjectType type, std::vector<TypeID>& out) const;

    // -- Optional VM Profiling -----------------------------------------------

    void set_vm_profile_enabled(bool enabled) noexcept;
    bool is_vm_profile_enabled() const noexcept;
    void set_vm_profile_timing_enabled(bool enabled) noexcept;
    bool is_vm_profile_timing_enabled() const noexcept;
    void reset_vm_profile() noexcept;
    VmProfileSnapshot vm_profile_snapshot() const;

    // Internal recorders used by VM/native propset plumbing.
    void record_vm_opcode(uint8_t opcode, uint64_t ns) noexcept;
    void record_vm_native_call(StringView name, uint64_t ns);
    void record_vm_script_call(StringView caller, StringView callee);
    void record_propset_get_or_create(uint64_t ns) noexcept;
    void record_propset_write_field(uint64_t ns) noexcept;
    void record_propset_write_field_site(TypeID propset_type, uint32_t offset);

    // -- Tuple Element Access ------------------------------------------------

    /// Read an element value from a tuple by index (for VM opcodes and const eval)
    Value read_tuple_element_by_index(HeapPtr tuple_ptr, const TupleDef* tuple_def, uint32_t element_index) const;

    /// Write an element value to a tuple by index (for VM opcodes)
    /// @return true on success, false on failure
    bool write_tuple_element_by_index(HeapPtr tuple_ptr, const TupleDef* tuple_def, uint32_t element_index, const Value& value);

    /// Read an element value from a tuple by index (for const eval)
    /// @param tuple_ptr Pointer to tuple on heap
    /// @param tuple_type_id Type ID of the tuple
    /// @param element_index Index of the element (0-based)
    /// @return The element value, or Value with invalid_type_id on failure
    Value read_tuple_element(HeapPtr tuple_ptr, TypeID tuple_type_id, uint32_t element_index) const;

    // -- Sum Type Access -----------------------------------------------------

    /// Write the discriminant tag of a sum type (heap version)
    void write_sum_tag(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t tag_value);
    /// Write the discriminant tag of a sum type (raw pointer version for stack values)
    void write_sum_tag(void* data, const SumDef* sum_def, uint32_t tag_value);

    /// Write the payload of a sum type variant (heap version)
    void write_sum_payload(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t variant_idx, const Value& payload);
    /// Write the payload of a sum type variant (raw pointer version for stack values)
    void write_sum_payload(void* data, const SumDef* sum_def, uint32_t variant_idx, const Value& payload);

    /// Notify GC write barrier after storing a value of `value_type_id` into `container`.
    void write_barrier_for_value(HeapPtr container, TypeID value_type_id, const Value& value, uint8_t* written_data = nullptr);

    /// Read the discriminant tag of a sum type (heap version)
    uint32_t read_sum_tag(HeapPtr sum_ptr, const SumDef* sum_def) const;
    /// Read the discriminant tag of a sum type (raw pointer version for stack values)
    uint32_t read_sum_tag(void* data, const SumDef* sum_def) const;

    /// Read the payload of a sum type variant (heap version)
    Value read_sum_payload(HeapPtr sum_ptr, const SumDef* sum_def, uint32_t variant_idx) const;
    /// Read the payload of a sum type variant (raw pointer version for stack values)
    Value read_sum_payload(void* data, const SumDef* sum_def, uint32_t variant_idx) const;

    /// Allocate an array on the script heap
    /// @param element_type_id The type ID of array elements
    /// @param count Number of elements in the array
    /// @return HeapPtr to the allocated array, or HeapPtr{0} on failure
    HeapPtr alloc_array(TypeID element_type_id, uint32_t count);

    /// Get an element from an array
    /// @param array_ptr Heap pointer to the array
    /// @param index The index
    /// @param out_value Output parameter for the value (if valid)
    /// @return true if index valid, false otherwise
    bool array_get(HeapPtr array_ptr, uint32_t index, Value& out_value) const;

    /// Set an element in an array
    /// @param array_ptr Heap pointer to the array
    /// @param index The index
    /// @param value The value to set
    /// @return true if successful
    bool array_set(HeapPtr array_ptr, uint32_t index, const Value& value);

    /// Get the size of an array
    /// @param array_ptr Heap pointer to the array
    /// @return Number of elements
    size_t array_size(HeapPtr array_ptr) const;

    /// Create a specialized array based on element type (NEW API)
    /// @param element_type_id The type ID of array elements
    /// @param initial_capacity Initial capacity (0 for default)
    /// @return HeapPtr to array instance, or HeapPtr{0} on failure
    HeapPtr create_array_typed(TypeID element_type_id, size_t initial_capacity = 0);

    /// Get IArray pointer from HeapPtr (NEW API)
    /// @param array_ptr Heap pointer to array
    /// @return Pointer to IArray, or nullptr if not an array
    IArray* get_array_typed(HeapPtr array_ptr) const;

    /// Allocate a map on the script heap
    /// @param key_type_id The type ID of map keys
    /// @param value_type_id The type ID of map values
    /// @return HeapPtr to the allocated map, or HeapPtr{0} on failure
    HeapPtr alloc_map(TypeID key_type_id, TypeID value_type_id);

    /// Get a value from a map
    /// @param map_ptr Heap pointer to the map
    /// @param key The key to lookup
    /// @param out_value Output parameter for the value (if found)
    /// @return true if key was found, false otherwise
    bool map_get(HeapPtr map_ptr, const Value& key, Value& out_value) const;

    /// Set a key-value pair in a map
    /// @param map_ptr Heap pointer to the map
    /// @param key The key
    /// @param value The value to set
    /// @return true if inserted, false if overwritten
    bool map_set(HeapPtr map_ptr, const Value& key, const Value& value);

    /// Check if a map contains a key
    /// @param map_ptr Heap pointer to the map
    /// @param key The key to check
    /// @return true if the key exists
    bool map_contains(HeapPtr map_ptr, const Value& key) const;

    /// Get the size of a map
    /// @param map_ptr Heap pointer to the map
    /// @return Number of key-value pairs in the map
    size_t map_size(HeapPtr map_ptr) const;

    /// Remove a key-value pair from a map
    /// @param map_ptr Heap pointer to the map
    /// @param key The key
    /// @return true if removed, false if missing
    bool map_remove(HeapPtr map_ptr, const Value& key);

    /// Clear all entries from a map
    /// @param map_ptr Heap pointer to the map
    void map_clear(HeapPtr map_ptr);

    /// Start iterating over a map
    /// @param map_ptr Heap pointer to the map
    /// @return Heap pointer to the iterator
    HeapPtr map_iter_begin(HeapPtr map_ptr);

    /// Get next key-value pair from map iterator
    /// @param iter_ptr Heap pointer to the iterator
    /// @param key Output: the key
    /// @param value Output: the value
    /// @return true if valid, false if iteration complete
    bool map_iter_next(HeapPtr iter_ptr, Value& key, Value& value);

    /// End map iteration and cleanup
    /// @param map_ptr Heap pointer to the map
    /// @param iter_ptr Heap pointer to the iterator
    void map_iter_end(HeapPtr map_ptr, HeapPtr iter_ptr);

    /// Invoke a ScriptClosure with the given arguments
    Value call_closure(ScriptClosure closure, const Vector<Value>& args);

    /// Materialize language-level zero/default values for heap-backed categories
    /// within an already allocated storage blob.
    ///
    /// This converts raw zeroed memory into valid defaults for non-nullable
    /// heap categories (string/array/map), recursively for value aggregates.
    /// Closures remain nullable and keep HeapPtr{0}.
    void initialize_zero_defaults(TypeID type_id, uint8_t* base);

    /// Load a config file and materialize its top-level struct into a C++ type.
    /// The config file contains a bare struct literal. A user prelude module makes
    /// native types visible without explicit imports.
    /// For [[native]] types, the heap struct has identical layout to T, so we
    /// return a direct pointer into the script heap (zero-copy).
    /// @tparam T C++ type registered via ModuleBuilder::native_struct<T>()
    /// @param path Module-style path to the .smalls config file
    /// @param prelude_module Optional module path for type declarations (persists if set)
    /// @return Pointer to T on the script heap, or nullptr on failure
    template <typename T>
    T* load_config(StringView path, StringView prelude_module = "");

    /// Sets the user prelude module (types visible without import in all scripts)
    void set_user_prelude(StringView module_path);

    /// Gets the current user prelude script
    Script* user_prelude() const { return user_prelude_; }

    TypeTable type_table_;
    ScriptHeap heap_;
    std::unique_ptr<GarbageCollector> gc_;
    Vector<Value> stack_;

    GarbageCollector* gc() { return gc_.get(); }

    void destruct_object(HeapPtr ptr);
    void* get_value_data_ptr(const Value& v) noexcept;
    void enumerate_module_globals(GCRootVisitor& visitor);

    template <typename Callback>
    void scan_fixed_array_heap_refs(const Type* arr_type, uint8_t* base, Callback&& callback);

    template <typename Callback>
    void scan_value_heap_refs(TypeID type_id, uint8_t* base, Callback&& callback);

    void push(Value val) { stack_.push_back(val); }
    Value pop()
    {
        Value v = stack_.back();
        stack_.pop_back();
        return v;
    }
    Value& top() { return stack_.back(); }
    bool stack_empty() const { return stack_.empty(); }

private:
    friend class DelayedCommands;
    ExecutionResult finish_execution(Value result);
    void cancel_delayed_commands() noexcept;

    bool capture_propset_record_values(const PropsetRecordBindings& bindings,
        std::span<const PropsetFieldSelection> input, std::span<RecordPage> output, std::string& error, bool complete);
    friend struct ModuleBuilder;
    friend class nw::PreparedObjectFields;
    friend class nw::PreparedObjectStrings;

    // The mixed native publisher checks every participant before any store.
    bool can_publish_propset_arrays(const PreparedPropsetArrays& prepared) const noexcept;
    void publish_propset_arrays_unchecked(PreparedPropsetArrays&& prepared) noexcept;
    bool can_publish_propset_fields(const PreparedPropsetFields& prepared) const noexcept;
    void publish_propset_fields_unchecked(PreparedPropsetFields&& prepared) noexcept;

    enum class CompilerStateRetention : uint8_t {
        full,
        source_map,
        bytecode_only,
    };

    CompilerStateRetention compiler_state_retention() const noexcept;
    size_t evict_cached_modules(const absl::flat_hash_set<String>& module_names);
    void maybe_compact_script_state(Script* script);
    static String normalize_module_name(StringView path);

    // Helper to register all primitive type operators
    void register_primitive_operators();

    // Module cache: module path -> Script
    // Scripts allocated from allocator(), not heap
    absl::flat_hash_map<String, Script*> modules_;

    // Cached line offsets for source mapping
    absl::flat_hash_map<String, Vector<size_t>> line_offsets_;

    // Bytecode cache: Script -> BytecodeModule
    // BytecodeModules are owned by Runtime
    absl::flat_hash_map<Script*, std::unique_ptr<BytecodeModule>> bytecode_cache_;

    // Generic function instantiation cache
    struct InstantiationKey {
        String module;
        String function;
        Vector<TypeID> type_args;

        bool operator==(const InstantiationKey& other) const = default;

        template <typename H>
        friend H AbslHashValue(H h, const InstantiationKey& k)
        {
            h = H::combine(std::move(h), k.module, k.function);
            for (auto t : k.type_args) {
                h = H::combine(std::move(h), t);
            }
            return h;
        }
    };
    absl::flat_hash_map<InstantiationKey, GenericInstantiation> instantiation_cache_;

    struct GenericFunctionTemplateKey {
        String module;
        String function;

        bool operator==(const GenericFunctionTemplateKey& other) const = default;

        template <typename H>
        friend H AbslHashValue(H h, const GenericFunctionTemplateKey& k)
        {
            return H::combine(std::move(h), k.module, k.function);
        }
    };

    struct GenericFunctionTemplate {
        uint32_t type_param_count = 0;
    };

    void register_generic_function_templates(Script* script);
    const GenericFunctionTemplate* find_generic_function_template(StringView module, StringView function) const;
    FunctionDefinition* materialize_generic_function_template(
        Script* defining_script,
        StringView function_name,
        std::unique_ptr<Script>& template_holder,
        String* error_out);
    bool discover_script_tests(Script* script, BytecodeModule* module, String* error_out);

    absl::flat_hash_map<GenericFunctionTemplateKey, GenericFunctionTemplate> generic_function_templates_;
    absl::flat_hash_map<String, String> generic_template_module_sources_;

    // Generic type instantiation cache
    struct TypeInstantiationKey {
        TypeID generic_type_id;
        Vector<TypeID> type_args;

        bool operator==(const TypeInstantiationKey& other) const = default;

        template <typename H>
        friend H AbslHashValue(H h, const TypeInstantiationKey& k)
        {
            h = H::combine(std::move(h), k.generic_type_id);
            for (auto t : k.type_args) {
                h = H::combine(std::move(h), t);
            }
            return h;
        }
    };
    absl::flat_hash_map<TypeInstantiationKey, TypeID> type_instantiation_cache_;

    // VM instance
    std::unique_ptr<VirtualMachine> vm_;

    // Stack of modules currently being loaded (for circular dependency detection)
    Vector<String> loading_stack_;

    // Paths to search for module files
    Vector<std::filesystem::path> module_paths_;
    std::filesystem::path selected_package_directory_;

    // Validated package entry points are owned by the compiled-module cache for
    // this Runtime/service generation. They are not GC-managed closures.
    ProfileArchiveMigration profile_archive_migration_ = nullptr;
    std::string profile_archive_migration_root_;
    BytecodeModule* profile_hook_module_ = nullptr;
    const CompiledFunction* profile_init_hook_ = nullptr;
    const CompiledFunction* profile_object_instantiated_hook_ = nullptr;
    const CompiledFunction* profile_initialize_blueprints_hook_ = nullptr;
    const CompiledFunction* profile_prepare_items_hook_ = nullptr;
    const CompiledFunction* profile_match_qualifier_hook_ = nullptr;
    std::array<const CompiledFunction*, 5> profile_display_hooks_{};
    const CompiledFunction* profile_startup_models_hook_ = nullptr;
    const CompiledFunction* profile_preview_resources_hook_ = nullptr;
    const CompiledFunction* profile_creature_models_hook_ = nullptr;
    const CompiledFunction* profile_model_uses_hook_ = nullptr;
    const CompiledFunction* profile_toolset_models_hook_ = nullptr;
    const CompiledFunction* profile_object_inspections_hook_ = nullptr;
    const CompiledFunction* profile_object_lists_hook_ = nullptr;
    const CompiledFunction* profile_creature_classes_hook_ = nullptr;
    const CompiledFunction* profile_replication_views_hook_ = nullptr;
    const CompiledFunction* profile_propset_assignments_hook_ = nullptr;
    const CompiledFunction* profile_text_assignments_hook_ = nullptr;
    const CompiledFunction* profile_tile_assignments_hook_ = nullptr;
    const CompiledFunction* profile_validate_array_assignments_hook_ = nullptr;
    const CompiledFunction* profile_validate_record_assignments_hook_ = nullptr;
    const CompiledFunction* profile_validate_record_edits_hook_ = nullptr;
    const CompiledFunction* profile_validate_primitive_assignments_hook_ = nullptr;
    const CompiledFunction* profile_prepare_primitive_assignments_hook_ = nullptr;
    bool run_profile_primitive_candidates(const PropsetFieldBindings&, std::span<const ProfilePrimitiveCandidate>,
        ProfilePrimitiveValues, ProfilePrimitiveValues, String&, ProfileValidationStatus*, std::vector<ProfileRecordCandidate>*);
    bool capture_profile_primitive_records(const Value& selections, std::span<const ProfilePrimitiveCandidate> writes,
        std::span<const Value> arguments, std::vector<ProfileRecordCandidate>& output, String& error);

    const CompiledFunction* profile_validate_tile_rows_hook_ = nullptr;
    const CompiledFunction* profile_validate_area_insertions_hook_ = nullptr;
    const CompiledFunction* profile_prepare_area_duplicates_hook_ = nullptr;
    const CompiledFunction* profile_prepare_area_placements_hook_ = nullptr;
    std::vector<ProfileTextSource> profile_text_sources_;
    void compile_profile_text_sources(const CompiledFunction* intrinsic_hook);
    const CompiledFunction* profile_rule_catalogues_hook_ = nullptr;
    const CompiledFunction* profile_record_views_hook_ = nullptr;
    // Explicit profile_record_views refreshes this owned cache; captures reuse it.
    std::optional<std::vector<ProfileRecordView>> cached_record_views_;
    std::vector<ProfileResourcePreparation> profile_resource_preparations_;
    void compile_profile_resource_preparations();
    const CompiledFunction* profile_information_hook_ = nullptr;
    const CompiledFunction* profile_class_rules_hook_ = nullptr;
    const CompiledFunction* profile_equip_item_hook_ = nullptr;
    const CompiledFunction* profile_unequip_item_hook_ = nullptr;
    const CompiledFunction* profile_can_equip_item_for_authoring_hook_ = nullptr;
    const CompiledFunction* profile_publish_equipment_changes_hook_ = nullptr;
    const CompiledFunction* profile_resolve_ability_policy_hook_ = nullptr;
    const CompiledFunction* profile_begin_ability_hook_ = nullptr;
    const CompiledFunction* profile_continue_ability_hook_ = nullptr;
    const CompiledFunction* profile_complete_ability_hook_ = nullptr;
    const CompiledFunction* profile_door_hook_type_hook_ = nullptr;
    const CompiledFunction* profile_door_hook_type_for_appearance_hook_ = nullptr;
    const CompiledFunction* profile_replace_sound_radius_hook_ = nullptr;
    const CompiledFunction* profile_cursor_resource_hook_ = nullptr;
    std::array<ProfileScriptFieldBinding, static_cast<size_t>(ObjectScriptSlot::count)> profile_script_slots_{};
    TypeID profile_enemy_faction_type_ = invalid_type_id;
    uint32_t profile_enemy_faction_offset_ = UINT32_MAX;
    TypeID profile_door_state_propset_type_ = invalid_type_id;
    uint32_t profile_door_open_state_offset_ = UINT32_MAX;
    uint32_t profile_door_locked_offset_ = UINT32_MAX;
    uint32_t profile_door_trapped_offset_ = UINT32_MAX;
    uint32_t profile_door_linked_to_offset_ = UINT32_MAX;
    uint32_t profile_door_linked_to_flags_offset_ = UINT32_MAX;
    TypeID profile_placeable_state_propset_type_ = invalid_type_id;
    uint32_t profile_placeable_useable_offset_ = UINT32_MAX;
    uint32_t profile_placeable_has_inventory_offset_ = UINT32_MAX;
    uint32_t profile_placeable_static_offset_ = UINT32_MAX;
    uint32_t profile_placeable_locked_offset_ = UINT32_MAX;
    uint32_t profile_placeable_trapped_offset_ = UINT32_MAX;
    TypeID profile_trigger_state_propset_type_ = invalid_type_id;
    uint32_t profile_trigger_type_offset_ = UINT32_MAX;
    uint32_t profile_trigger_trapped_offset_ = UINT32_MAX;
    uint32_t profile_trigger_linked_to_offset_ = UINT32_MAX;
    uint32_t profile_trigger_linked_to_flags_offset_ = UINT32_MAX;
    std::span<const std::pair<String, String>> active_script_params_;
    JournalScriptHooks journal_script_hooks_{};
    CreatureAnimationSet creature_animations_;
    void load_profile_creature_animations(const CompiledFunction* hook);
    void load_profile_display_hooks();
    void load_profile_gameplay_hooks();

    // Memory and resource management for scripts
    MemoryArena arena_;
    MemoryScope scope_;
    ResourceManager resman_;
    bool resman_needs_build_ = false;
    String script_sources_evicted_module_; // First eviction invalidates provenance.

    // Diagnostic handler (can be overridden for LSP, etc.)
    Context* diagnostic_context_ = nullptr;
    DiagnosticConfig diagnostic_config_{};

    // Cached primitive type IDs for fast type checking
    TypeID void_id_{};
    TypeID int_id_{};
    TypeID float_id_{};
    TypeID string_id_{};
    TypeID string_backing_id_{};
    TypeID bool_id_{};
    TypeID any_id_{};
    TypeID vec3_id_{};
    TypeID object_id_{};
    TypeID any_array_id_{};
    TypeID any_map_id_{};
    absl::flat_hash_map<TypeID, nw::ObjectType> object_subtype_tags_;
    absl::flat_hash_map<nw::ObjectType, TypeID> object_tag_types_;

    // Operator registries
    // Key: (operator, lhs_type, rhs_type) -> overload
    absl::flat_hash_map<std::tuple<TokenType, TypeID, TypeID>, BinaryOpOverload> binary_ops_;
    // Key: (operator, operand_type) -> overload
    absl::flat_hash_map<std::pair<TokenType, TypeID>, UnaryOpOverload> unary_ops_;
    // Dedicated str/hash operators keyed by TypeID alone
    absl::flat_hash_map<TypeID, ScriptFunctionRef> str_ops_;
    absl::flat_hash_map<TypeID, ScriptFunctionRef> hash_ops_;
    // Native hash executors (e.g. default structural hash); looked up when hash_ops_ has no entry
    absl::flat_hash_map<TypeID, std::function<Value(const Value&)>> native_hash_ops_;

    // Type metadata (only for types with non-default metadata)
    absl::flat_hash_map<TypeID, TypeMetadata> type_metadata_;

    // Operator alias metadata (eq/hash validation)
    absl::flat_hash_map<TypeID, OperatorAliasInfo> operator_alias_info_;

    // Native module interfaces (for .smalli generation)
    Vector<ModuleInterface> native_interfaces_;

    // Native functions for VM execution
    Vector<NativeFunction> native_functions_;
    absl::flat_hash_map<String, uint32_t> native_function_names_;

    // External functions (unified native + cross-module script)
    Vector<ExternalFunction> external_functions_;
    absl::flat_hash_map<InternedString, uint32_t> external_function_names_;

    // Native struct layouts registered from C++ for validation
    absl::flat_hash_map<String, NativeStructLayout> native_struct_layouts_;

    // Maps C++ type_index to smalls qualified name for native structs
    absl::flat_hash_map<std::type_index, String> native_struct_type_names_;

    // Native value layouts registered from C++ for inline POD-like interop.
    absl::flat_hash_map<String, NativeValueTypeLayout> native_value_type_layouts_;

    // Maps C++ type_index to smalls qualified name for native value types.
    absl::flat_hash_map<std::type_index, String> native_value_type_names_;

    // Built-in core prelude module
    Script* core_prelude_ = nullptr;
    Script* core_test_ = nullptr;
    Script* user_prelude_ = nullptr;

    Vector<HeapPtr> config_roots_;
    Vector<HeapPtr> pinned_roots_;
    Vector<uint32_t> pinned_roots_free_;
    // Non-owning. Queues detach on world teardown or before bytecode is freed.
    Vector<DelayedCommands*> delayed_queues_;
    absl::flat_hash_map<std::pair<String, TypeID>, HeapPtr> config_array_cache_;
    // Cold provenance is separate so repeated config lookups stay HeapPtr-only.
    struct CachedConfigSource {
        HeapPtr array;
        uint64_t resource_generation = 0;
        uint64_t script_resource_generation = 0;
        DataSourceDescription description;
        String error = "Config sources were not recorded";
    };
    absl::flat_hash_map<std::pair<String, TypeID>, CachedConfigSource> config_source_cache_;
    String config_sources_invalidated_path_;
    absl::flat_hash_map<String, DataSpec> data_specs_;
    absl::flat_hash_map<String, size_t> data_spec_retained_vm_bytes_;

    Value load_config_value(StringView path, StringView prelude_module);
    bool capture_script_config_inputs(StringView path, StringView entry_type,
        std::span<const String> members, std::span<const int32_t> indices,
        DataSourceDescription& output, std::string& error) const;
    Value load_data_spec_as_config_array(
        StringView path, TypeID config_type, const DataSpec& spec);
    void register_package_data_specs();
    void load_profile_hooks();
    void execute_profile_init();

    uint32_t test_count_ = 0;
    uint32_t test_failures_ = 0;
    bool script_tests_enabled_ = false;

    bool vm_profile_enabled_ = false;
    bool vm_profile_timing_enabled_ = false;
    std::array<uint64_t, 256> vm_opcode_count_{};
    std::array<uint64_t, 256> vm_opcode_ns_{};
    uint64_t vm_instruction_count_ = 0;
    uint64_t vm_native_call_count_ = 0;
    uint64_t vm_native_call_ns_ = 0;
    absl::flat_hash_map<String, std::pair<uint64_t, uint64_t>> vm_native_hist_;
    absl::flat_hash_map<String, uint64_t> vm_script_call_hist_;
    uint64_t vm_propset_get_or_create_count_ = 0;
    uint64_t vm_propset_get_or_create_ns_ = 0;
    uint64_t vm_propset_write_field_count_ = 0;
    uint64_t vm_propset_write_field_ns_ = 0;
    absl::flat_hash_map<String, uint64_t> vm_propset_write_site_hist_;

    friend struct NativeStructBuilder;
    friend struct ModuleBuilder;

public:
    /// Builds a module for registering C++ interfaces
    ModuleBuilder build_module(StringView path);

    /// Validates a smalls struct against a registered native layout
    /// @param struct_name Name of the struct type
    /// @param struct_def The smalls StructDef to validate
    /// @return true if valid, false if mismatch (logs error)
    bool validate_native_struct(StringView struct_name, const StructDef* struct_def) const;

    /// Returns the smalls qualified name for a native struct C++ type, or empty if not registered
    StringView native_struct_qualified_name(std::type_index idx) const
    {
        auto it = native_struct_type_names_.find(idx);
        if (it != native_struct_type_names_.end()) {
            return it->second;
        }
        return {};
    }

    /// Returns the smalls qualified name for a native value C++ type, or empty if not registered
    StringView native_value_type_qualified_name(std::type_index idx) const
    {
        auto it = native_value_type_names_.find(idx);
        if (it != native_value_type_names_.end()) {
            return it->second;
        }
        return {};
    }
};

// == Native Value Type Registration ==========================================

/// Complete C++ value layout for inline native value types.
struct NativeValueTypeLayout {
    String type_name;
    size_t size;
    size_t alignment;
};

// == Native Struct Registration ==============================================

/// Information about a native C++ struct field
struct NativeFieldInfo {
    String name;
    size_t offset;
    TypeID type_id;
};

/// Complete C++ struct layout for validation
struct NativeStructLayout {
    String type_name;
    size_t size;
    size_t alignment;
    Vector<NativeFieldInfo> fields;
};

// Forward declaration
struct ModuleBuilder;

/// Builder for registering native struct layouts
struct NativeStructBuilder {
    NativeStructBuilder(NativeStructLayout& layout, ModuleBuilder& parent)
        : layout_(layout)
        , parent_(parent)
    {
    }

    /// Registers a field using pointer-to-member (auto-deduces offset and type)
    template <typename T, typename FieldType>
    NativeStructBuilder& field(StringView field_name, FieldType T::* member_ptr);

    /// Finishes struct registration and returns to ModuleBuilder
    ModuleBuilder& end_struct();

private:
    NativeStructLayout& layout_;
    ModuleBuilder& parent_;
};

/// Helper to deduce TypeID from C++ primitive/handle type
template <typename T>
TypeID deduce_type_id()
{
    auto& rt = nw::kernel::runtime();

    // Primitives
    if constexpr (std::is_same_v<T, int32_t>) {
        return rt.int_type();
    } else if constexpr (std::is_same_v<T, float>) {
        return rt.float_type();
    } else if constexpr (std::is_same_v<T, bool>) {
        return rt.bool_type();
    }
    // Engine value types
    else if constexpr (std::is_same_v<T, glm::vec3>) {
        return rt.vec3_type();
    } else if constexpr (std::is_same_v<T, ObjectHandle>) {
        return rt.object_type();
    }
    // Native value types
    else if constexpr (std::is_same_v<T, nw::Resref>) {
        return rt.type_id("core.types.ResRef");
    } else if constexpr (std::is_same_v<T, nw::Resource>) {
        return rt.type_id("core.types.Resource");
    } else if constexpr (std::is_same_v<T, nw::TextRef>) {
        return rt.type_id("core.types.TextRef");
    }
    // ScriptString (mapped to smalls string)
    else if constexpr (std::is_same_v<T, ScriptString>) {
        return rt.string_type();
    }
    // ScriptClosure (mapped to smalls function type)
    else if constexpr (std::is_same_v<T, ScriptClosure>) {
        return rt.any_type(); // function types are polymorphic; resolved at load time
    }
    // Enums with int32_t storage map to smalls int.
    else if constexpr (std::is_enum_v<T>) {
        static_assert(sizeof(T) == sizeof(int32_t),
            "native enum fields must have int32_t storage");
        return rt.int_type();
    }
    // Registered native value types map by C++ type.
    else if constexpr (std::is_class_v<T>) {
        StringView name = rt.native_value_type_qualified_name(std::type_index(typeid(T)));
        if (!name.empty()) {
            return rt.type_id(name);
        }
        static_assert(always_false<T>(),
            "Unsupported class type in [[native]] structs");
        return invalid_type_id;
    }
    // Unsupported type
    else {
        static_assert(always_false<T>(),
            "Unsupported type in [[native]] structs");
        return invalid_type_id;
    }
}

template <typename T, typename FieldType>
NativeStructBuilder& NativeStructBuilder::field(StringView field_name, FieldType T::* member_ptr)
{
    size_t offset = reinterpret_cast<size_t>(&(static_cast<T*>(nullptr)->*member_ptr));
    TypeID type_id = deduce_type_id<FieldType>();

    layout_.fields.push_back(NativeFieldInfo{
        .name = String(field_name),
        .offset = offset,
        .type_id = type_id});
    return *this;
}

inline ModuleBuilder& NativeStructBuilder::end_struct()
{
    return parent_;
}

// == ModuleBuilder ===========================================================
// ============================================================================

/// Builder for registering C++/internal modules with types and functions
struct ModuleBuilder {
    explicit ModuleBuilder(Runtime* runtime, StringView path);
    ~ModuleBuilder();

    /// Registers a C++ type as opaque (engine-only, no script access to fields)
    template <typename T>
    ModuleBuilder& add_opaque_type(StringView name);

    /// Registers a C++ value type with layout validation
    template <typename T>
    ModuleBuilder& value_type(StringView name);

    /// Registers a native struct with field-level validation
    template <typename T>
    NativeStructBuilder& native_struct(StringView name);

    /// Registers a C++ function with parameter names for interface generation
    template <typename Ret, typename... Args>
    ModuleBuilder& function(StringView name, Ret (*func)(Args...));

    /// Registers a handle type with the runtime
    ModuleBuilder& handle_type(StringView name, uint8_t runtime_type);

    /// Finalizes and registers the module in the runtime
    void finalize();

private:
    Runtime* runtime_;
    String path_;
    /// Reserved for the not-yet-written script allocation in the constructor.
    [[maybe_unused]] Script* script_;
    ModuleInterface interface_;
    bool finalized_ = false;
    std::unique_ptr<NativeStructBuilder> current_struct_builder_;
};

// == Template Implementations ================================================

template <typename T>
ModuleBuilder& ModuleBuilder::add_opaque_type(StringView name)
{
    Type type{
        .name = nw::kernel::strings().intern(name),
        .type_params = {},
        .type_kind = TK_opaque,
        .size = sizeof(T),
        .alignment = alignof(T),
    };
    runtime_->register_type(name, type);
    interface_.opaque_types.push_back(String(name));

    return *this;
}

template <typename T>
ModuleBuilder& ModuleBuilder::value_type(StringView name)
{
    String qualified_name = path_ + "." + String(name);

    static_assert(std::is_trivially_copyable_v<T>,
        "native value types must be trivially copyable");

    const Type* smalls_type = runtime_->get_type(qualified_name);
    if (!smalls_type) {
        smalls_type = runtime_->get_type(name);
    }

    if (smalls_type && smalls_type->type_kind != TK_unspecified
        && smalls_type->size != sizeof(T)) {
        LOG_F(ERROR, "[runtime] Layout mismatch for '{}': C++ size={}, smalls size={}",
            smalls_type->name.view(), sizeof(T), smalls_type->size);
        return *this;
    }

    if (smalls_type && smalls_type->type_kind != TK_unspecified
        && smalls_type->alignment != alignof(T)) {
        LOG_F(ERROR, "[runtime] Layout mismatch for '{}': C++ alignment={}, smalls alignment={}",
            smalls_type->name.view(), alignof(T), smalls_type->alignment);
        return *this;
    }

    TypeID type_id = runtime_->type_table_.reserve(qualified_name);
    if (type_id != invalid_type_id && type_id.value >= 1
        && static_cast<size_t>(type_id.value) <= runtime_->type_table_.types_.size()) {
        Type& type = runtime_->type_table_.types_[static_cast<size_t>(type_id.value - 1)];
        if (type.type_kind == TK_unspecified || type.type_kind == TK_opaque) {
            type.type_kind = TK_opaque;
            type.primitive_kind = PK_unspecified;
            type.size = sizeof(T);
            type.alignment = alignof(T);
            type.contains_heap_refs = false;
        }
    }

    runtime_->native_value_type_layouts_[qualified_name] = NativeValueTypeLayout{
        .type_name = qualified_name,
        .size = sizeof(T),
        .alignment = alignof(T),
    };
    runtime_->native_value_type_names_[std::type_index(typeid(T))] = qualified_name;

    LOG_F(INFO, "[runtime] Registered value_type '{}': size={}, alignment={}",
        qualified_name, sizeof(T), alignof(T));

    // Add to interface for .smalli generation
    interface_.opaque_types.push_back(String(name));

    return *this;
}

template <typename T>
NativeStructBuilder& ModuleBuilder::native_struct(StringView name)
{
    String qualified_name = path_ + "." + String(name);

    // Create and register the layout immediately
    NativeStructLayout& layout = runtime_->native_struct_layouts_[qualified_name];
    layout.type_name = qualified_name;
    layout.size = sizeof(T);
    layout.alignment = alignof(T);

    // Register C++ type → qualified name for make_value/value_cast
    runtime_->native_struct_type_names_[std::type_index(typeid(T))] = qualified_name;

    LOG_F(INFO, "[native] Registered native struct '{}': size={}, alignment={}",
        qualified_name, sizeof(T), alignof(T));

    // Add to interface for .smalli generation
    interface_.opaque_types.push_back(String(name));

    // Create and store the struct builder
    current_struct_builder_ = std::make_unique<NativeStructBuilder>(layout, *this);
    return *current_struct_builder_;
}

template <typename T>
T* HeapPtrT<T>::get() const
{
    if (ptr.value == 0) return nullptr;
    return static_cast<T*>(nw::kernel::runtime().heap_.get_ptr(ptr));
}

// == Type Mapping Helpers ====================================================

namespace detail {

/// Maps C++ types to smalls TypeID at compile time
template <typename T>
TypeID cpp_to_typeid(Runtime* rt)
{
    if (!rt) {
        return invalid_type_id;
    }

    using Bare = std::remove_cv_t<std::remove_reference_t<T>>;

    if constexpr (std::is_same_v<Bare, int32_t> || std::is_same_v<Bare, int>) {
        return rt->int_type();
    } else if constexpr (std::is_same_v<Bare, float>) {
        return rt->float_type();
    } else if constexpr (std::is_same_v<Bare, bool>) {
        return rt->bool_type();
    } else if constexpr (std::is_same_v<Bare, void>) {
        return rt->void_type();
    } else if constexpr (std::is_same_v<Bare, ScriptString>) {
        return rt->string_type();
    } else if constexpr (std::is_same_v<Bare, ScriptClosure>) {
        return rt->any_type();
    } else if constexpr (std::is_same_v<Bare, TypedHandle>) {
        return invalid_type_id; // script is source of truth for handle types
    } else if constexpr (std::is_enum_v<Bare>) {
        static_assert(sizeof(Bare) == sizeof(int32_t),
            "native enum parameters must have int32_t storage");
        return rt->int_type();
    } else if constexpr (std::is_same_v<Bare, ObjectHandle>) {
        return rt->object_type();
    } else if constexpr (std::is_same_v<Bare, glm::vec3>) {
        return rt->vec3_type();
    } else if constexpr (std::is_same_v<Bare, IArray*> || (std::is_pointer_v<Bare> && std::is_base_of_v<IArray, std::remove_pointer_t<Bare>>)) {
        return rt->any_array_type(); // Wildcard: matches any array<T>
    } else if constexpr (std::is_same_v<Bare, Value>) {
        return rt->any_type(); // Dynamic type: script determines actual type
    } else if constexpr (std::is_class_v<Bare>) {
        StringView value_name = rt->native_value_type_qualified_name(std::type_index(typeid(Bare)));
        if (!value_name.empty()) {
            return rt->type_id(value_name);
        }
        StringView name = rt->native_struct_qualified_name(std::type_index(typeid(Bare)));
        if (!name.empty()) {
            return rt->type_id(name);
        }
        return invalid_type_id;
    } else {
        return invalid_type_id;
    }
}

template <typename T>
T value_cast(Runtime* rt, const Value& v)
{
    using Bare = std::remove_cv_t<std::remove_reference_t<T>>;
    if constexpr (std::is_same_v<Bare, int32_t> || std::is_same_v<Bare, int>) {
        return static_cast<Bare>(v.data.ival);
    } else if constexpr (std::is_same_v<Bare, float>) {
        return static_cast<Bare>(v.data.fval);
    } else if constexpr (std::is_same_v<Bare, bool>) {
        return static_cast<Bare>(v.data.bval);
    } else if constexpr (std::is_same_v<Bare, ScriptString>) {
        return ScriptString{v.data.hptr};
    } else if constexpr (std::is_same_v<Bare, ScriptClosure>) {
        return ScriptClosure{v.data.hptr};
    } else if constexpr (std::is_same_v<Bare, TypedHandle>) {
        if (!rt || v.data.hptr.value == 0) {
            return Bare{};
        }
        auto* handle = rt->get_handle(v.data.hptr);
        if (!handle) { return Bare{}; }
        TypeID expected = rt->handle_type_to_typeid_[handle->type];
        if (expected == invalid_type_id || v.type_id != expected) {
            return Bare{};
        }
        return *handle;
    } else if constexpr (std::is_enum_v<Bare>) {
        return static_cast<Bare>(v.data.ival);
    } else if constexpr (std::is_same_v<Bare, ObjectHandle>) {
        if (!rt || !rt->is_object_like_type(v.type_id)) {
            return Bare{};
        }
        return v.data.oval;
    } else if constexpr (std::is_same_v<Bare, glm::vec3>) {
        Bare result{};
        if (rt && v.type_id == rt->vec3_type()) {
            if (void* data = rt->get_value_data_ptr(v)) {
                std::memcpy(&result, data, sizeof(Bare));
            }
        }
        return result;
    } else if constexpr (std::is_same_v<Bare, IArray*> || (std::is_pointer_v<Bare> && std::is_base_of_v<IArray, std::remove_pointer_t<Bare>>)) {
        if (!rt || v.storage != ValueStorage::heap || v.data.hptr.value == 0) {
            return Bare{};
        }

        IArray* arr = rt->get_array_typed(v.data.hptr);
        if (!arr) {
            return Bare{};
        }

        if constexpr (std::is_same_v<Bare, IArray*>) {
            return arr;
        } else {
            return dynamic_cast<Bare>(arr);
        }
    } else if constexpr (std::is_same_v<Bare, Value>) {
        return v;
    } else if constexpr (std::is_class_v<Bare>) {
        Bare result{};
        StringView value_name = rt ? rt->native_value_type_qualified_name(std::type_index(typeid(Bare))) : StringView{};
        if (!value_name.empty()) {
            if (rt) {
                if (void* data = rt->get_value_data_ptr(v)) {
                    std::memcpy(&result, data, sizeof(Bare));
                }
            }
            return result;
        }
        if (!rt || v.data.hptr.value == 0) { return result; }
        std::memcpy(&result, rt->heap_.get_ptr(v.data.hptr), sizeof(Bare));
        return result;
    } else {
        return Bare{};
    }
}

template <typename T>
Value make_value(Runtime* rt, const T& val)
{
    using Bare = std::remove_cv_t<std::remove_reference_t<T>>;
    if constexpr (std::is_same_v<Bare, int32_t> || std::is_same_v<Bare, int>) {
        return Value::make_int(val);
    } else if constexpr (std::is_same_v<Bare, float>) {
        return Value::make_float(val);
    } else if constexpr (std::is_same_v<Bare, bool>) {
        return Value::make_bool(val);
    } else if constexpr (std::is_same_v<Bare, ScriptString>) {
        return Value::make_string(val.ptr);
    } else if constexpr (std::is_same_v<Bare, TypedHandle>) {
        if (!rt) { return Value{}; }
        TypeID type_id = rt->handle_type_to_typeid_[val.type];
        if (type_id == invalid_type_id) {
            return Value{};
        }
        HeapPtr ptr = rt->intern_handle(val, OwnershipMode::VM_OWNED);
        if (ptr.value != 0) {
            return Value::make_heap(ptr, type_id);
        }
        return Value{};
    } else if constexpr (std::is_same_v<Bare, ObjectHandle>) {
        if (!rt) { return Value{}; }
        Value out = Value::make_object(val);
        TypeID mapped = rt->object_subtype_for_tag(val.type);
        out.type_id = mapped != invalid_type_id ? mapped : rt->object_type();
        return out;
    } else if constexpr (std::is_same_v<Bare, glm::vec3>) {
        if (!rt) { return Value{}; }
        HeapPtr ptr = rt->heap_.allocate(sizeof(Bare), alignof(Bare), rt->vec3_type());
        if (ptr.value == 0) { return Value{}; }
        std::memcpy(rt->heap_.get_ptr(ptr), &val, sizeof(Bare));
        return Value::make_heap(ptr, rt->vec3_type());
    } else if constexpr (std::is_enum_v<Bare>) {
        return Value::make_int(static_cast<int32_t>(val));
    } else if constexpr (std::is_same_v<Bare, Value>) {
        return val;
    } else if constexpr (std::is_class_v<Bare>) {
        if (!rt) { return Value{}; }
        StringView value_name = rt->native_value_type_qualified_name(std::type_index(typeid(Bare)));
        if (!value_name.empty()) {
            TypeID tid = rt->type_id(value_name);
            if (tid == invalid_type_id) { return Value{}; }
            HeapPtr ptr = rt->heap_.allocate(sizeof(Bare), alignof(Bare), tid);
            if (ptr.value == 0) { return Value{}; }
            std::memcpy(rt->heap_.get_ptr(ptr), &val, sizeof(Bare));
            return Value::make_heap(ptr, tid);
        }
        StringView name = rt->native_struct_qualified_name(std::type_index(typeid(Bare)));
        if (name.empty()) { return Value{}; }
        TypeID tid = rt->type_id(name);
        if (tid == invalid_type_id) { return Value{}; }
        const auto* def = rt->get_struct_def(tid);
        if (!def) { return Value{}; }
        // Native return fields live on the C++ stack until copied. Allocation
        // may collect; keep reflected references rooted across that boundary.
        Runtime::ScopedRoots roots{*rt, def->heap_ref_count};
        const auto* bytes = reinterpret_cast<const uint8_t*>(&val);
        for (uint32_t i = 0; i < def->heap_ref_count; ++i) {
            HeapPtr child;
            std::memcpy(&child, bytes + def->heap_ref_offsets[i], sizeof(child));
            if (!child.value) { continue; }
            const auto* header = rt->heap_.try_get_header(child);
            if (!header) { return Value{}; }
            roots.add(Value::make_heap(child, header->type_id));
            if (rt->gc()) { rt->gc()->write_barrier_root(child); }
        }
        HeapPtr ptr = rt->alloc_struct(tid);
        if (ptr.value == 0) { return Value{}; }
        std::memcpy(rt->heap_.get_ptr(ptr), &val, sizeof(Bare));
        if (rt->gc()) {
            for (uint32_t i = 0; i < def->heap_ref_count; ++i) {
                HeapPtr child;
                std::memcpy(&child, bytes + def->heap_ref_offsets[i], sizeof(child));
                if (child.value) { rt->gc()->write_barrier(ptr, child); }
            }
        }
        return Value::make_heap(ptr, tid);
    } else {
        return Value{};
    }
}

} // namespace detail

template <typename T>
bool Runtime::read_struct_data_field(
    const void* struct_data, const StructDef* def, uint32_t field_index, T& output) const
{
    using Bare = std::remove_cv_t<std::remove_reference_t<T>>;
    static_assert(std::is_trivially_copyable_v<Bare>,
        "inline Smalls fields must be copied into trivially copyable C++ types");

    if (!struct_data || !def || field_index >= def->field_count) {
        return false;
    }

    const FieldDef& field = def->fields[field_index];
    const TypeID cpp_type = detail::cpp_to_typeid<Bare>(const_cast<Runtime*>(this));
    const Type* field_type = get_type(field.type_id);
    if (cpp_type == invalid_type_id || !field_type
        || !native_types_compatible(cpp_type, field.type_id)
        || field_type->size != sizeof(Bare)
        || field.offset > def->size
        || sizeof(Bare) > def->size - field.offset) {
        return false;
    }

    std::memcpy(&output, static_cast<const uint8_t*>(struct_data) + field.offset, sizeof(Bare));
    return true;
}

/// ModuleBuilder::function() implementation with signature extraction
template <typename Ret, typename... Args>
ModuleBuilder& ModuleBuilder::function(StringView name, Ret (*func)(Args...))
{
    FunctionMetadata meta;
    meta.name = String(name);
    meta.return_type = detail::cpp_to_typeid<Ret>(runtime_);

    // Extract parameter types
    if constexpr (sizeof...(Args) > 0) {
        (meta.params.push_back(ParamMetadata{
             String(""), // Parameter name not available from function pointer
             detail::cpp_to_typeid<Args>(runtime_)}),
            ...);
    }

    interface_.functions.push_back(meta);

    // Create wrapper for VM execution
    NativeFunctionWrapper wrapper = [func](Runtime* rt, const Value* args, uint8_t argc) -> Value {
        if (argc != sizeof...(Args)) {
            return Value{};
        }

        auto invoke = [&]<size_t... I>(std::index_sequence<I...>) {
            if constexpr (std::is_void_v<Ret>) {
                func(detail::value_cast<Args>(rt, args[I])...);
                return Value(rt->void_type());
            } else {
                return detail::make_value(rt, func(detail::value_cast<Args>(rt, args[I])...));
            }
        };

        return invoke(std::index_sequence_for<Args...>{});
    };

    // Register with runtime
    runtime_->register_native_function(NativeFunction{
        .name = path_ + "." + String(name),
        .wrapper = std::move(wrapper),
        .metadata = std::move(meta)});

    return *this;
}

// == load_config<T> Implementation ===========================================

template <typename T>
T* Runtime::load_config(StringView path, StringView prelude_module)
{
    Value val = load_config_value(path, prelude_module);
    if (val.type_id == invalid_type_id || val.storage != ValueStorage::heap || val.data.hptr.value == 0) {
        return nullptr;
    }

    config_roots_.push_back(val.data.hptr);

    return static_cast<T*>(heap_.get_ptr(val.data.hptr));
}

template <typename Callback>
void Runtime::scan_fixed_array_heap_refs(const Type* arr_type, uint8_t* base, Callback&& callback)
{
    if (!arr_type || arr_type->type_kind != TK_fixed_array || !arr_type->contains_heap_refs) {
        return;
    }

    TypeID elem_type_id = arr_type->type_params[0].as<TypeID>();
    int32_t count = arr_type->type_params[1].as<int32_t>();
    const Type* elem_type = get_type(elem_type_id);
    if (!elem_type || count <= 0) {
        return;
    }

    uint32_t elem_size = elem_type->size;
    for (int32_t i = 0; i < count; ++i) {
        uint8_t* elem_base = base + static_cast<uint32_t>(i) * elem_size;

        if (elem_type->type_kind == TK_struct && elem_type->contains_heap_refs) {
            auto struct_id = elem_type->type_params[0].as<StructID>();
            const StructDef* def = type_table_.get(struct_id);
            if (!def) {
                continue;
            }
            for (uint32_t j = 0; j < def->heap_ref_count; ++j) {
                HeapPtr* ptr = reinterpret_cast<HeapPtr*>(elem_base + def->heap_ref_offsets[j]);
                if (ptr->value != 0) {
                    callback(ptr);
                }
            }
        } else if (elem_type->type_kind == TK_fixed_array && elem_type->contains_heap_refs) {
            scan_fixed_array_heap_refs(elem_type, elem_base, callback);
        } else if (type_table_.is_heap_type(elem_type_id)) {
            HeapPtr* ptr = reinterpret_cast<HeapPtr*>(elem_base);
            if (ptr->value != 0) {
                callback(ptr);
            }
        }
    }
}

template <typename Callback>
void Runtime::scan_value_heap_refs(TypeID type_id, uint8_t* base, Callback&& callback)
{
    const Type* type = get_type(type_id);
    if (!type) { return; }

    while (type->type_kind == TK_newtype || type->type_kind == TK_alias) {
        type_id = type->type_params[0].as<TypeID>();
        type = get_type(type_id);
        if (!type) { return; }
    }

    if (type_table_.is_heap_type(type_id)) {
        HeapPtr* ptr = reinterpret_cast<HeapPtr*>(base);
        if (ptr->value != 0) {
            callback(ptr);
        }
        return;
    }

    if (!type->contains_heap_refs) { return; }

    switch (type->type_kind) {
    case TK_struct: {
        auto struct_id = type->type_params[0].as<StructID>();
        const StructDef* def = type_table_.get(struct_id);
        if (!def) { return; }
        for (uint32_t i = 0; i < def->heap_ref_count; ++i) {
            HeapPtr* ptr = reinterpret_cast<HeapPtr*>(base + def->heap_ref_offsets[i]);
            if (ptr->value != 0) {
                callback(ptr);
            }
        }
        break;
    }
    case TK_tuple: {
        auto tuple_id = type->type_params[0].as<TupleID>();
        const TupleDef* def = type_table_.get(tuple_id);
        if (!def) { return; }
        for (uint32_t i = 0; i < def->element_count; ++i) {
            scan_value_heap_refs(def->element_types[i], base + def->offsets[i], callback);
        }
        break;
    }
    case TK_sum: {
        auto sum_id = type->type_params[0].as<SumID>();
        const SumDef* def = type_table_.get(sum_id);
        if (!def) { return; }

        uint32_t tag = *reinterpret_cast<uint32_t*>(base + def->tag_offset);
        if (tag >= def->variant_count) { return; }

        const VariantDef& variant = def->variants[tag];
        if (variant.payload_type == invalid_type_id) { return; }

        uint8_t* payload_base = base + def->union_offset + variant.payload_offset;
        scan_value_heap_refs(variant.payload_type, payload_base, callback);
        break;
    }
    case TK_fixed_array:
        scan_fixed_array_heap_refs(type, base, callback);
        break;
    default:
        break;
    }
}

} // nw::smalls

template <>
struct fmt::formatter<nw::smalls::TypeID> : fmt::formatter<std::string_view> {
    template <typename FormatContext>
    auto format(nw::smalls::TypeID type_id, FormatContext& ctx) const
    {
        return fmt::formatter<std::string_view>::format(nw::kernel::runtime().type_name(type_id), ctx);
    }
};

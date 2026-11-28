#include "ScalarVariables.hpp"

#include "../kernel/Kernel.hpp"

#include "../util/error_context.hpp"
#include "Module.hpp"
#include "ObjectManager.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace nw {
namespace {
static_assert(std::is_nothrow_move_assignable_v<ScalarVariablePage>);
void require(bool value, const char* error)
{
    if (!value) { throw std::runtime_error(error); }
}
struct Budget {
    size_t bytes = 0;
    void add(size_t count, size_t width = 1)
    {
        require(count <= (scalar_variable_bytes_limit - bytes) / width, "Scalar variable storage exceeds limit");
        bytes += count * width;
    }
    void text(const std::string& value)
    {
        require(value.size() <= scalar_variable_text_limit && value.find('\0') == value.npos, "Invalid scalar variable text size or NUL");
        add(value.capacity());
        add(1);
        (void)nlohmann::json(value).dump();
    }
};
uint8_t types(const LocalVar& value)
{
    return static_cast<uint8_t>((value.flags.test(LocalVarType::integer) ? 1 : 0)
        | (value.flags.test(LocalVarType::float_) ? 2 : 0)
        | (value.flags.test(LocalVarType::string) ? 4 : 0));
}
bool before(const ScalarVariableRow& lhs, const ScalarVariableRow& rhs)
{
    return std::tie(lhs.value.name, lhs.value.type) < std::tie(rhs.value.name, rhs.value.type);
}
} // namespace

bool capture_scalar_variable_assignments(const ObjectManager& objects,
    std::span<const ScalarVariableTarget> input, std::span<ScalarVariableAssignment> output, std::string& error)
{
    ERRARE("[objects/variables] capture {} slots", input.size());
    try {
        require_with_context(input.size() <= scalar_variable_page_limit && input.size() == output.size(),
            "Invalid variable capture capacity");
        std::array<ObjectHandle, scalar_variable_batch_limit> owners{};
        size_t owner_count = 0;
        Budget budget;
        budget.add(input.size(), sizeof(ScalarVariableAssignment));
        std::vector<ScalarVariableAssignment> staged(input.size());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& target = input[i];
            ERRARE("[objects/variables] capture owner {} slot '{}' type {}", target.owner.to_ull(), std::string_view(target.name), int(target.type));
            require_with_context(valid_scalar_variable_selection({target.owner}), "Invalid variable owner");
            require_with_context(target.type >= ScalarVariableType::integer && target.type <= ScalarVariableType::string,
                "Invalid variable slot type");
            require_with_context(std::find(input.begin(), input.begin() + i, target) == input.begin() + i,
                "Repeated variable capture slot");
            const auto selected = std::span{owners}.first(owner_count);
            if (std::ranges::find(selected, target.owner) == selected.end()) {
                require_with_context(owner_count < owners.size(), "Variable capture exceeds 16 owners");
                owners[owner_count++] = target.owner;
            }
            budget.text(target.name);
            const auto* object = objects.get_object_base(target.owner);
            require_with_context(object && object->handle() == target.owner, "Stale variable owner");
            const auto* module = object->as_module();
            const auto* locals = module ? &module->locals : objects.components().find_locals(target.owner);
            auto& row = staged[i];
            row.expected.name = target.name;
            row.expected.type = target.type;
            if (locals) {
                const auto found = std::find_if(locals->begin(), locals->end(), [&](const auto& entry) { return entry.first == target.name; });
                row.expected_present = found != locals->end() && found->second.flags.test(static_cast<uint8_t>(target.type));
                if (row.expected_present) {
                    switch (target.type) {
                    case ScalarVariableType::integer:
                        row.expected.integer = found->second.integer;
                        break;
                    case ScalarVariableType::floating:
                        require_with_context(std::isfinite(found->second.float_), "Non-finite variable value");
                        row.expected.floating = found->second.float_;
                        break;
                    case ScalarVariableType::string:
                        budget.text(found->second.string);
                        row.expected.string = found->second.string;
                        break;
                    }
                }
            }
            budget.text(row.expected.name);
            budget.text(row.expected.string);
            row.desired = row.expected;
            row.desired_present = row.expected_present;
            if (target.type != ScalarVariableType::string || !row.expected_present) {
                budget.add(row.desired.string.capacity() + 1);
            }
        }
        static_assert(std::is_nothrow_move_assignable_v<ScalarVariableAssignment>);
        std::ranges::move(staged, output.begin());
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

PreparedObjectVariables::PreparedObjectVariables(PreparedObjectVariables&& other) noexcept { *this = std::move(other); }
PreparedObjectVariables& PreparedObjectVariables::operator=(PreparedObjectVariables&& other) noexcept
{
    if (this != &other) {
        rows_ = std::move(other.rows_);
        generation_ = std::exchange(other.generation_, 0);
    }
    return *this;
}

bool prepare_object_variables(std::span<const ObjectVariableAssignments> input,
    uint64_t service_generation, PreparedObjectVariables& output, std::string& error)
{
    ERRARE("[objects/variables] prepare {} owners generation {}", input.size(), service_generation);
    try {
        require_with_context(service_generation && service_generation == kernel::services().generation(), "Stale variable service generation");
        require_with_context(input.size() <= scalar_variable_batch_limit, "Variable assignments exceed 16 owners");
        PreparedObjectVariables staged;
        staged.rows_.reserve(input.size());
        size_t count = 0, missing = 0;
        Budget budget;
        budget.add(input.size_bytes());
        auto& objects = kernel::objects();
        for (const auto& row : input) {
            ERRARE("[objects/variables] owner {}", row.owner.to_ull());
            require_with_context(valid_scalar_variable_selection({row.owner}) && objects.valid(row.owner), "Variable owner is not live");
            require_with_context(std::none_of(staged.rows_.begin(), staged.rows_.end(), [&](const auto& prior) { return prior.owner == row.owner; }),
                "Repeated variable owner");
            require_with_context(row.slots.size() <= scalar_variable_page_limit - count, "Variable assignments exceed 128 slots");
            count += row.slots.size();
            budget.add(row.slots.size_bytes());
            for (const auto& slot : row.slots) {
                budget.add(slot.expected.name.capacity() + 1);
                budget.add(slot.desired.name.capacity() + 1);
                budget.add(slot.expected.string.capacity() + 1);
                budget.add(slot.desired.string.capacity() + 1);
            }
            auto* module = row.owner.type == ObjectType::module ? objects.get<Module>(row.owner) : nullptr;
            const auto* source = module ? &module->locals : objects.components().find_locals(row.owner);
            LocalData empty;
            PreparedObjectVariables::Row next{row.owner, {}};
            const bool prepared = prepare_scalar_variable_assignments(source ? *source : empty, row.slots, next.value, error);
            require_with_context(prepared, error);
            if (!source) { ++missing; }
            staged.rows_.push_back(std::move(next));
        }
        objects.components().reserve_locals(missing);
        staged.generation_ = service_generation;
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool PreparedObjectVariables::can_publish() const noexcept
{
    if (!ready() || generation_ != kernel::services().generation()) { return false; }
    for (const auto& row : rows_) {
        if (!kernel::objects().valid(row.owner)) { return false; }
    }
    return true;
}

void PreparedObjectVariables::publish_unchecked() noexcept
{
    auto& objects = kernel::objects();
    for (auto& row : rows_) {
        auto* module = row.owner.type == ObjectType::module ? objects.get<Module>(row.owner) : nullptr;
        auto* destination = module ? &module->locals : objects.components().get_or_create_locals(row.owner);
        *destination = std::move(row.value);
    }
    generation_ = 0;
}

bool publish_object_variables(PreparedObjectVariables&& prepared) noexcept
{
    if (!prepared.can_publish()) { return false; }
    prepared.publish_unchecked();
    return true;
}

bool prepare_scalar_variable_assignments(const LocalData& input,
    std::span<const ScalarVariableAssignment> assignments, LocalData& output, std::string& error)
{
    error.clear();
    try {
        require_with_context(!assignments.empty() && assignments.size() <= scalar_variable_page_limit,
            "Scalar variable assignment count must be 1..128");
        Budget budget;
        budget.add(assignments.size_bytes());
        for (size_t i = 0; i < assignments.size(); ++i) {
            const auto& row = assignments[i];
            const auto& before = row.expected;
            const auto& after = row.desired;
            ERRARE("[objects/variables] slot {} name '{}' type {}", i, std::string_view(before.name), int(before.type));
            require_with_context(before.name == after.name && before.type == after.type,
                "Variable assignment changes slot identity");
            require_with_context(before.type >= ScalarVariableType::integer && before.type <= ScalarVariableType::string,
                "Invalid scalar variable type");
            for (const auto* value : {&before, &after}) {
                budget.text(value->name);
                budget.text(value->string);
                require_with_context(std::isfinite(value->floating)
                        && (value->type == ScalarVariableType::integer || value->integer == 0)
                        && (value->type == ScalarVariableType::floating || value->floating == 0)
                        && (value->type == ScalarVariableType::string || value->string.empty()),
                    "Invalid or inactive variable value");
            }
            const auto empty = [](const auto& value) { return !value.integer && value.floating == 0 && value.string.empty(); };
            require_with_context((row.expected_present || empty(before)) && (row.desired_present || empty(after)),
                "Absent variable carries a value");
            require_with_context(row.expected_present != row.desired_present || before != after,
                "Variable assignment has no effect");
            for (size_t j = 0; j < i; ++j) {
                require_with_context(assignments[j].expected.name != before.name || assignments[j].expected.type != before.type,
                    "Repeated variable assignment slot");
            }
            const auto found = std::find_if(input.begin(), input.end(), [&](const auto& entry) { return entry.first == before.name; });
            const bool present = found != input.end() && found->second.flags.test(static_cast<uint8_t>(before.type));
            require_with_context(present == row.expected_present, "Variable presence changed");
            if (present) {
                switch (before.type) {
                case ScalarVariableType::integer:
                    require_with_context(found->second.integer == before.integer, "Variable integer changed");
                    break;
                case ScalarVariableType::floating:
                    require_with_context(found->second.float_ == before.floating, "Variable float changed");
                    break;
                case ScalarVariableType::string:
                    require_with_context(found->second.string == before.string, "Variable string changed");
                    break;
                }
            }
        }
        LocalData staged = input;
        for (const auto& row : assignments) {
            const auto& value = row.desired;
            if (!row.desired_present) {
                staged.clear(value.name, static_cast<uint8_t>(value.type));
                continue;
            }
            switch (value.type) {
            case ScalarVariableType::integer:
                staged.set_int(value.name, value.integer);
                break;
            case ScalarVariableType::floating:
                staged.set_float(value.name, value.floating);
                break;
            case ScalarVariableType::string:
                staged.set_string(value.name, value.string);
                break;
            }
        }
        static_assert(std::is_nothrow_move_assignable_v<LocalData>);
        output = std::move(staged);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool valid_scalar_variable_selection(const ScalarVariableSelection& input) noexcept
{
    if (input.owner.id == object_invalid || input.owner.version == ObjectHandle::max_version
        || input.first > INT32_MAX || !input.count || input.count > scalar_variable_page_limit) { return false; }
    switch (input.owner.type) {
    case ObjectType::module:
    case ObjectType::area:
    case ObjectType::creature:
    case ObjectType::item:
    case ObjectType::trigger:
    case ObjectType::placeable:
    case ObjectType::door:
    case ObjectType::waypoint:
    case ObjectType::encounter:
    case ObjectType::store:
    case ObjectType::sound:
        return true;
    default:
        return false;
    }
}

bool validate_scalar_variable_pages(std::span<const ScalarVariablePage> input, std::string& error)
{
    error.clear();
    try {
        require(input.size() <= scalar_variable_batch_limit, "Scalar variable batch exceeds limit");
        Budget budget;
        budget.add(input.size_bytes());
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& page = input[i];
            require(valid_scalar_variable_selection(page.selection), "Invalid scalar variable selection");
            require(std::none_of(input.begin(), input.begin() + i, [&](const auto& other) { return other.selection == page.selection; }),
                "Repeated scalar variable selection");
            require(page.total <= INT32_MAX && page.selection.first <= page.total, "Invalid scalar variable range");
            require(page.rows.size() == std::min(page.selection.count, page.total - page.selection.first), "Incomplete scalar variable page");
            budget.add(page.rows.capacity(), sizeof(ScalarVariableRow));
            for (size_t j = 0; j < page.rows.size(); ++j) {
                const auto& row = page.rows[j];
                const auto& value = row.value;
                require(value.type >= ScalarVariableType::integer && value.type <= ScalarVariableType::string, "Invalid scalar variable type");
                require(!(row.present_types & ~7u) && (row.present_types & (1u << (static_cast<uint8_t>(value.type) - 1))), "Invalid scalar variable type mask");
                require((value.type == ScalarVariableType::integer || !value.integer)
                        && (value.type == ScalarVariableType::floating || value.floating == 0)
                        && (value.type == ScalarVariableType::string || value.string.empty()),
                    "Unexpected inactive scalar variable value");
                require(std::isfinite(value.floating), "Non-finite scalar variable float");
                budget.text(value.name);
                budget.text(value.string);
                if (j) {
                    require(before(page.rows[j - 1], row), "Unordered or repeated scalar variable row");
                    require(page.rows[j - 1].value.name != value.name || page.rows[j - 1].present_types == row.present_types,
                        "Inconsistent scalar variable type mask");
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

bool capture_scalar_variables(const ObjectManager& objects, std::span<const ScalarVariableSelection> input,
    std::span<ScalarVariablePage> output, std::string& error)
{
    error.clear();
    try {
        require(input.size() <= scalar_variable_batch_limit && input.size() == output.size(), "Invalid scalar variable batch capacity");
        std::vector<ScalarVariablePage> staged(input.size());
        Budget budget;
        budget.add(staged.size() * sizeof(ScalarVariablePage));
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& selection = input[i];
            require(valid_scalar_variable_selection(selection), "Invalid scalar variable selection");
            const auto* object = objects.get_object_base(selection.owner);
            require(object && object->handle() == selection.owner, "Stale scalar variable owner");
            const auto* module = object->as_module();
            const auto* locals = module ? &module->locals : objects.components().find_locals(selection.owner);
            auto& page = staged[i];
            page.selection = selection;
            size_t keys = 0;
            if (locals) {
                for (const auto& [name, value] : *locals) {
                    const auto count = static_cast<uint32_t>(std::popcount(types(value)));
                    require(count <= INT32_MAX - page.total, "Scalar variable total exceeds range");
                    page.total += count;
                    keys += count != 0;
                }
            }
            require(selection.first <= page.total, "Scalar variable offset exceeds total");
            const auto count = std::min(selection.count, page.total - selection.first);
            if (!count) { continue; }
            // LocalData is a hash table, not index-addressable. Borrow only across
            // this synchronous, read-only sort/copy; never across script execution.
            struct Key {
                std::string_view name;
                const LocalVar* value;
                uint8_t mask;
            };
            std::vector<Key> ordered;
            ordered.reserve(keys);
            for (const auto& [name, value] : *locals) {
                const auto mask = types(value);
                if (mask) { ordered.push_back({name, &value, mask}); }
            }
            std::ranges::sort(ordered, {}, &Key::name);
            budget.add(count, sizeof(ScalarVariableRow));
            page.rows.reserve(count);
            auto skip = selection.first;
            for (const auto& key : ordered) {
                for (uint8_t type = 1; type <= 3; ++type) {
                    if (!(key.mask & (1u << (type - 1)))) { continue; }
                    if (skip) {
                        --skip;
                        continue;
                    }
                    require(key.name.size() <= scalar_variable_text_limit, "Scalar variable name exceeds limit");
                    ScalarVariableRow row;
                    row.present_types = key.mask;
                    row.value.name = key.name;
                    row.value.type = static_cast<ScalarVariableType>(type);
                    if (row.value.type == ScalarVariableType::integer) { row.value.integer = key.value->integer; }
                    if (row.value.type == ScalarVariableType::floating) { row.value.floating = key.value->float_; }
                    if (row.value.type == ScalarVariableType::string) {
                        require(key.value->string.size() <= scalar_variable_text_limit, "Scalar variable string exceeds limit");
                        row.value.string = key.value->string;
                    }
                    budget.text(row.value.name);
                    budget.text(row.value.string);
                    page.rows.push_back(std::move(row));
                    if (page.rows.size() == count) { break; }
                }
                if (page.rows.size() == count) { break; }
            }
        }
        if (!validate_scalar_variable_pages(staged, error)) { return false; }
        std::ranges::move(staged, output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

} // namespace nw

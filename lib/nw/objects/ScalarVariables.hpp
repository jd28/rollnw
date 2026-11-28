#pragma once

#include "LocalData.hpp"
#include "ObjectHandle.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {
struct ObjectManager;
struct LocalData;

constexpr size_t scalar_variable_batch_limit = 16;
constexpr uint32_t scalar_variable_page_limit = 128;
constexpr size_t scalar_variable_text_limit = 16 * 1024;
constexpr size_t scalar_variable_bytes_limit = 1024 * 1024;

enum class ScalarVariableType : uint8_t { integer = 1,
    floating = 2,
    string = 3 };

struct ScalarVariableValue {
    std::string name;
    ScalarVariableType type = ScalarVariableType::integer;
    int32_t integer = 0;
    float floating = 0;
    std::string string;
    bool operator==(const ScalarVariableValue&) const = default;
};
struct ScalarVariableSelection {
    ObjectHandle owner{};
    uint32_t first = 0, count = scalar_variable_page_limit;
    bool operator==(const ScalarVariableSelection&) const = default;
};
struct ScalarVariableRow {
    ScalarVariableValue value;
    uint8_t present_types = 0; // Source name has integer=1, float=2, string=4, including outside this page.
    bool operator==(const ScalarVariableRow&) const = default;
};
struct ScalarVariablePage {
    ScalarVariableSelection selection;
    uint32_t total = 0;
    std::vector<ScalarVariableRow> rows;
    bool operator==(const ScalarVariablePage&) const = default;
};

struct ScalarVariableAssignment {
    ScalarVariableValue expected, desired; // Same name/type; inactive fields zero/empty.
    bool expected_present = false, desired_present = false;
    bool operator==(const ScalarVariableAssignment&) const = default;
};

struct ScalarVariableTarget {
    ObjectHandle owner;
    std::string name;
    ScalarVariableType type = ScalarVariableType::integer;
    auto operator<=>(const ScalarVariableTarget&) const = default;
};

// Exact typed slots, including absent destinations. <=128 slots / 16 owners,
// matching output size. Owns equal expected/desired values and presence. No
// component creation, native mutation or retained borrows; atomic output batch.
bool capture_scalar_variable_assignments(const ObjectManager& objects,
    std::span<const ScalarVariableTarget> input, std::span<ScalarVariableAssignment> output, std::string& error);

// Stage <=128 distinct typed slots against one original table. Absence uses a
// zero/empty value. Rename/type changes are removal + insertion in the same batch.
// Preserves every unselected slot, including object/location references. No live
// publication or component creation; caller owns output and publishes after admission
// and durability. Failure leaves output unchanged. Input/output may alias.
bool prepare_scalar_variable_assignments(const LocalData& input,
    std::span<const ScalarVariableAssignment> assignments, LocalData& output, std::string& error);

struct ObjectVariableAssignments {
    ObjectHandle owner;
    std::span<const ScalarVariableAssignment> slots;
};

// Exclusive owner-thread interval: no intervening writer, component changes,
// GC or service replacement. Owned staging, no retained native pointers.
class PreparedObjectVariables {
public:
    PreparedObjectVariables() = default;
    PreparedObjectVariables(const PreparedObjectVariables&) = delete;
    PreparedObjectVariables& operator=(const PreparedObjectVariables&) = delete;
    PreparedObjectVariables(PreparedObjectVariables&& other) noexcept;
    PreparedObjectVariables& operator=(PreparedObjectVariables&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend class PreparedObjectFields;
    friend bool prepare_object_variables(std::span<const ObjectVariableAssignments>, uint64_t, PreparedObjectVariables&, std::string&);
    friend bool publish_object_variables(PreparedObjectVariables&&) noexcept;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    struct Row {
        ObjectHandle owner;
        LocalData value;
    };
    std::vector<Row> rows_;
    uint64_t generation_ = 0;
};

// <=16 unique live owners, <=128 slots total. Empty batch prepares an empty token.
// Failure preserves output/native values; capacity can grow. No component creation.
bool prepare_object_variables(std::span<const ObjectVariableAssignments> input,
    uint64_t service_generation, PreparedObjectVariables& output, std::string& error);
bool publish_object_variables(PreparedObjectVariables&& prepared) noexcept;

// Owned scalar data v1; no presentation policy, object/location targets or grants.
// <=16 pages / 1 MiB owned batch, <=128 rows/page, <=16 KiB UTF-8/no-NUL names and
// strings. Empty names/strings are representable for inspection. Unused value
// fields are zero/empty; selected floats are finite. Rows sort by name then type.
// Total/first <=INT32_MAX, count 1..128, exact min(count,total-first) rows.
// first==total is a valid empty page. All validation/capture failures preserve output.
bool valid_scalar_variable_selection(const ScalarVariableSelection& input) noexcept;
bool validate_scalar_variable_pages(std::span<const ScalarVariablePage> input, std::string& error);

// Caller establishes authority and a stable sequence on the native owner thread.
// Equal span capacities; full handle checks; no object/component creation or VM
// calls. Scratch indexes scalar-bearing names with synchronous hash-entry borrows;
// O(K log K) time / O(K) descriptors, then copy only selected values. No borrow is
// retained. Object/location variables do not enter this scalar view.
bool capture_scalar_variables(const ObjectManager& objects, std::span<const ScalarVariableSelection> input,
    std::span<ScalarVariablePage> output, std::string& error);

} // namespace nw

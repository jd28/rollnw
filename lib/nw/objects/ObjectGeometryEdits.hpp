#pragma once

#include "../util/field_edit_failure.hpp"
#include "ObjectComponentSystem.hpp"

#include <span>
#include <string>
#include <vector>

namespace nw {

constexpr size_t object_spawn_owners_limit = 16;
constexpr size_t object_spawn_points_limit = 1024;
struct ObjectSpawnAssignment {
    ObjectHandle owner{};
    std::vector<ObjectSpawnPoint> expected, desired;
};

// Existing geometry only. Matching spans, <=16 unique owners, <=1024 finite
// points/owner. Atomic owned output; no native mutation or implicit authority.
bool capture_object_spawn_points(std::span<const ObjectHandle> owners,
    std::span<ObjectSpawnAssignment> output, std::string& error);

class PreparedObjectSpawnPoints {
public:
    PreparedObjectSpawnPoints() = default;
    PreparedObjectSpawnPoints(const PreparedObjectSpawnPoints&) = delete;
    PreparedObjectSpawnPoints& operator=(const PreparedObjectSpawnPoints&) = delete;
    PreparedObjectSpawnPoints(PreparedObjectSpawnPoints&& other) noexcept;
    PreparedObjectSpawnPoints& operator=(PreparedObjectSpawnPoints&& other) noexcept;
    bool ready() const noexcept { return generation_ != 0; }

private:
    friend class PreparedObjectFields;
    friend bool prepare_object_spawn_points(std::span<const ObjectSpawnAssignment>, uint64_t,
        PreparedObjectSpawnPoints&, std::string&, FieldEditFailure*);
    friend bool publish_object_spawn_points(PreparedObjectSpawnPoints&&) noexcept;
    bool can_publish() const noexcept;
    void publish_unchecked() noexcept;
    std::vector<ObjectSpawnAssignment> rows_;
    std::vector<ObjectID> areas_;
    uint64_t generation_ = 0;
};

// Exact float-bit CAS. Owner-thread prepare/publish; no interleaved writers.
// Publish revalidates all rows before swapping owned vectors; no allocation or
// component creation. Failure preserves prior output/native state.
bool prepare_object_spawn_points(std::span<const ObjectSpawnAssignment> input,
    uint64_t service_generation, PreparedObjectSpawnPoints& output,
    std::string& error, FieldEditFailure* failure = nullptr);
bool publish_object_spawn_points(PreparedObjectSpawnPoints&& prepared) noexcept;

} // namespace nw

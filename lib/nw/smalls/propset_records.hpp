#pragma once

#include "propset_snapshot.hpp"
#include "record_snapshot.hpp"

namespace nw::smalls {

struct PropsetRecordDescription {
    TypeID schema = invalid_type_id;
    uint32_t field = 0;
    PropsetNativeStorage native_storage = PropsetNativeStorage::propset;
    TypeID array_type = invalid_type_id;
    TypeID record_type = invalid_type_id;
    RecordPage layout; // Complete columns; no live values or native offsets.
};

class PropsetRecordBindings {
public:
    std::span<const PropsetRecordDescription> fields() const noexcept { return fields_; }
    uint64_t generation() const noexcept { return generation_; }

private:
    friend struct Runtime;
    uint64_t generation_ = 0;
    std::vector<PropsetRecordDescription> fields_;
};

struct PropsetRecordTarget {
    ObjectHandle owner{};
    uint32_t binding = 0;
};

struct PropsetRecordAssignment {
    ObjectHandle owner{};
    uint32_t binding = 0;
    RecordPage expected, desired; // Complete arrays: first=0, total=count.
};

} // namespace nw::smalls

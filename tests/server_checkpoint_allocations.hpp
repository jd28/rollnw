#pragma once

#include <cstddef>

#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
namespace nw::test {

// Linux 64-bit test executable linker instrumentation. Counts instrumented C++
// allocation calls on this thread, including failed attempts. It does not count
// malloc/custom pools or allocation calls internal to linked shared libraries.
// Stop before assertions/logging. Nested scopes must stop in reverse order;
// each instrumented call belongs to the innermost active scope.
class CheckpointAllocationScope {
public:
    CheckpointAllocationScope() noexcept;
    ~CheckpointAllocationScope();
    CheckpointAllocationScope(const CheckpointAllocationScope&) = delete;
    CheckpointAllocationScope& operator=(const CheckpointAllocationScope&) = delete;
    CheckpointAllocationScope(CheckpointAllocationScope&&) = delete;
    CheckpointAllocationScope& operator=(CheckpointAllocationScope&&) = delete;

    size_t stop() noexcept;

private:
    size_t calls_ = 0;
    size_t* prior_ = nullptr;
    bool active_ = true;
};

} // namespace nw::test
#endif

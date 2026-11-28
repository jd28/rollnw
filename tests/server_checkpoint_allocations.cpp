#include "server_checkpoint_allocations.hpp"

#ifdef ROLLNW_CHECKPOINT_ALLOCATIONS
#include <limits>
#include <new>

namespace {
thread_local size_t* active_counter = nullptr;

void count_allocation() noexcept
{
    if (active_counter && *active_counter != std::numeric_limits<size_t>::max()) { ++*active_counter; }
}
} // namespace

namespace nw::test {
CheckpointAllocationScope::CheckpointAllocationScope() noexcept
    : prior_{active_counter}
{
    active_counter = &calls_;
}

CheckpointAllocationScope::~CheckpointAllocationScope() { stop(); }

size_t CheckpointAllocationScope::stop() noexcept
{
    if (active_) {
        active_counter = prior_;
        active_ = false;
    }
    return calls_;
}
} // namespace nw::test

// GNU/LLVM --wrap rewrites unresolved references only. These forward to the
// actual standard allocation functions, preserving alignment, throwing/nothrow
// behavior, zero-size handling and matching ordinary delete implementations.
// CMake enables these Itanium-ABI size_t='m' symbols only for Linux 64-bit tests.
extern "C" {
void* __real__Znwm(size_t);
void* __real__Znam(size_t);
void* __real__ZnwmRKSt9nothrow_t(size_t, const std::nothrow_t&) noexcept;
void* __real__ZnamRKSt9nothrow_t(size_t, const std::nothrow_t&) noexcept;
void* __real__ZnwmSt11align_val_t(size_t, std::align_val_t);
void* __real__ZnamSt11align_val_t(size_t, std::align_val_t);
void* __real__ZnwmSt11align_val_tRKSt9nothrow_t(size_t, std::align_val_t, const std::nothrow_t&) noexcept;
void* __real__ZnamSt11align_val_tRKSt9nothrow_t(size_t, std::align_val_t, const std::nothrow_t&) noexcept;

void* __wrap__Znwm(size_t size)
{
    count_allocation();
    return __real__Znwm(size);
}
void* __wrap__Znam(size_t size)
{
    count_allocation();
    return __real__Znam(size);
}
void* __wrap__ZnwmRKSt9nothrow_t(size_t size, const std::nothrow_t& tag) noexcept
{
    count_allocation();
    return __real__ZnwmRKSt9nothrow_t(size, tag);
}
void* __wrap__ZnamRKSt9nothrow_t(size_t size, const std::nothrow_t& tag) noexcept
{
    count_allocation();
    return __real__ZnamRKSt9nothrow_t(size, tag);
}
void* __wrap__ZnwmSt11align_val_t(size_t size, std::align_val_t alignment)
{
    count_allocation();
    return __real__ZnwmSt11align_val_t(size, alignment);
}
void* __wrap__ZnamSt11align_val_t(size_t size, std::align_val_t alignment)
{
    count_allocation();
    return __real__ZnamSt11align_val_t(size, alignment);
}
void* __wrap__ZnwmSt11align_val_tRKSt9nothrow_t(size_t size, std::align_val_t alignment, const std::nothrow_t& tag) noexcept
{
    count_allocation();
    return __real__ZnwmSt11align_val_tRKSt9nothrow_t(size, alignment, tag);
}
void* __wrap__ZnamSt11align_val_tRKSt9nothrow_t(size_t size, std::align_val_t alignment, const std::nothrow_t& tag) noexcept
{
    count_allocation();
    return __real__ZnamSt11align_val_tRKSt9nothrow_t(size, alignment, tag);
}
} // extern "C"
#endif

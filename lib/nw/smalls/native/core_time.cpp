#include "../stdlib.hpp"

#include "../../kernel/Kernel.hpp"
#include "../../util/scope_exit.hpp"
#include "../DelayedCommands.hpp"
#include "../VirtualMachine.hpp"

#include <algorithm>
#include <utility>

namespace nw::smalls {
namespace {

thread_local ScopedDelayedCommands* active = nullptr;

bool delay_ticks(int32_t ticks, ScriptClosure callback)
{
    return active && active->queue
        && active->queue->enqueue(kernel::runtime(), active->tick, ticks, callback);
}

} // namespace

void register_core_time(Runtime& rt)
{
    rt.module("core.time")
        .function("delay_ticks", &delay_ticks)
        .finalize();
}

ScopedDelayedCommands::ScopedDelayedCommands(DelayedCommands* commands, const uint64_t& current_tick) noexcept
    : queue(commands)
    , tick(current_tick)
    , previous(std::exchange(active, this))
{
}

ScopedDelayedCommands::~ScopedDelayedCommands() noexcept
{
    active = previous;
}

void Runtime::cancel_delayed_commands() noexcept
{
    while (!delayed_queues_.empty()) {
        delayed_queues_.back()->clear();
    }
}

void DelayedCommands::clear() noexcept
{
    if (!runtime_) { return; }
    for (const auto& entry : heap_) {
        runtime_->unpin_root(entry.root);
    }
    heap_.clear();
    sequence_ = 0;
    auto& queues = runtime_->delayed_queues_;
    queues.erase(std::find(queues.begin(), queues.end(), this));
    runtime_ = nullptr;
}

bool DelayedCommands::enqueue(Runtime& rt, uint64_t now, int32_t ticks, ScriptClosure callback)
{
    if (ticks < 0 || !callback || heap_.size() >= capacity || sequence_ == UINT64_MAX
        || (runtime_ && runtime_ != &rt)) {
        return false;
    }
    const uint64_t delay = std::max(1, ticks);
    if (delay > UINT64_MAX - now) { return false; }
    const auto* header = rt.heap_.try_get_header(callback.ptr);
    const auto* type = header ? rt.get_type(header->type_id) : nullptr;
    if (!type || type->type_kind != TK_function || rt.get_function_param_count(header->type_id)
        || rt.get_function_return_type(header->type_id) != rt.void_type()) {
        return false;
    }
    // A root retains VM heap objects. It cannot extend a frame or a propset borrow.
    for (const auto* uv : rt.get_closure(callback.ptr)->upvalues) {
        const auto storage = uv->location->storage;
        if (storage == ValueStorage::stack || storage == ValueStorage::propset) { return false; }
    }
    if (!runtime_) {
        rt.delayed_queues_.push_back(this);
        runtime_ = &rt;
    }
    const auto root = rt.pin_root(callback.ptr);
    try {
        heap_.push_back({now + delay, sequence_++, root});
    } catch (...) {
        rt.unpin_root(root);
        throw;
    }
    std::push_heap(heap_.begin(), heap_.end(), std::greater<>{});
    return true;
}

bool DelayedCommands::execute_due(uint64_t now, uint64_t gas_limit, ExecutionResult& result)
{
    if (!due(now) || !gas_limit) { return false; }

    // Pop before calling into Smalls. A nested delay can grow or reorder the heap.
    std::pop_heap(heap_.begin(), heap_.end(), std::greater<>{});
    const auto root = heap_.back().root;
    heap_.pop_back();
    auto& rt = *runtime_;
    const auto release = create_scope_exit([&] { rt.unpin_root(root); });
    auto* closure = rt.get_closure(rt.pinned_roots_[root - 1]);
    result = rt.finish_execution(rt.vm_->execute_closure(closure, {}, gas_limit));
    return true;
}

} // namespace nw::smalls

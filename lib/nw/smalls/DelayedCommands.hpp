#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace nw::smalls {

struct Runtime;
struct ExecutionResult;
struct ScriptClosure;

// A simulation world owns one stable queue. The VM retains only root slots
// and a borrow of the queue so it can cancel work before unloading code.
class DelayedCommands {
public:
    static constexpr size_t capacity = 4096;

    DelayedCommands() = default;
    ~DelayedCommands() { clear(); }
    DelayedCommands(const DelayedCommands&) = delete;
    DelayedCommands& operator=(const DelayedCommands&) = delete;

    size_t size() const noexcept { return heap_.size(); }
    bool due(uint64_t tick) const noexcept { return !heap_.empty() && heap_.front().deadline <= tick; }
    void clear() noexcept;
    bool enqueue(Runtime& rt, uint64_t now, int32_t ticks, ScriptClosure callback);
    bool execute_due(uint64_t now, uint64_t gas_limit, ExecutionResult& result);

private:
    struct Entry {
        uint64_t deadline;
        uint64_t sequence;
        uint32_t root;

        bool operator>(const Entry& other) const noexcept
        {
            return deadline != other.deadline ? deadline > other.deadline : sequence > other.sequence;
        }
    };
    std::vector<Entry> heap_;
    Runtime* runtime_ = nullptr;
    uint64_t sequence_ = 0;
};

// Nested simulation calls restore the enclosing world's scheduling context.
struct ScopedDelayedCommands {
    ScopedDelayedCommands(DelayedCommands* queue, const uint64_t& tick) noexcept;
    ~ScopedDelayedCommands() noexcept;
    ScopedDelayedCommands(const ScopedDelayedCommands&) = delete;
    ScopedDelayedCommands& operator=(const ScopedDelayedCommands&) = delete;

    DelayedCommands* queue;
    const uint64_t& tick;
    ScopedDelayedCommands* previous;
};

} // namespace nw::smalls

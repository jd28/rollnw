#include "sim_scripts.hpp"

#include "../log.hpp"
#include "../smalls/Bytecode.hpp"
#include "../smalls/GarbageCollector.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace nw::server {
namespace {

nw::smalls::Value make_script_object_arg(nw::smalls::Runtime& rt, ObjectHandle h)
{
    auto v = nw::smalls::Value::make_object(h);
    const auto subtype = (h != ObjectHandle{}) ? rt.object_subtype_for_tag(h.type) : nw::smalls::invalid_type_id;
    v.type_id = (subtype != nw::smalls::invalid_type_id) ? subtype : rt.object_type();
    return v;
}

uint64_t percentile_ns(const std::vector<uint64_t>& sorted, double p) noexcept
{
    if (sorted.empty()) {
        return 0;
    }
    const double idx_d = std::ceil(p * static_cast<double>(sorted.size())) - 1.0;
    const size_t idx = static_cast<size_t>(std::clamp(idx_d, 0.0, static_cast<double>(sorted.size() - 1)));
    return sorted[idx];
}

} // namespace

bool dispatch_sim_scripts(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    std::span<const SimScriptCall> calls,
    std::span<SimScriptStatus> out_status,
    SimScriptTickStats& out_stats, std::vector<SimScriptAttack>* attacks)
{
    if (calls.size() != out_status.size()) {
        return false;
    }
    if (attacks) { attacks->clear(); }
    out_stats.requested += calls.size();
    if (calls.empty()) {
        return true;
    }

    const uint64_t per_call_cap = budget.per_call_gas_limit > 0
        ? budget.per_call_gas_limit
        : sim_default_per_call_gas_limit;
    uint64_t remaining_tick_gas = budget.per_tick_gas_budget > 0
        ? budget.per_tick_gas_budget
        : sim_default_per_tick_gas_budget;
    remaining_tick_gas -= std::min(remaining_tick_gas, out_stats.total_gas_used);

    nw::Vector<nw::smalls::Value> args;
    args.reserve(2);
    auto attack_type = smalls::invalid_type_id;

    for (size_t i = 0; i < calls.size(); ++i) {
        const auto& call = calls[i];
        if (call.module.empty() || call.function.empty()) {
            out_status[i] = SimScriptStatus::missing;
            ++out_stats.missing;
            continue;
        }
        if (remaining_tick_gas == 0) {
            out_status[i] = SimScriptStatus::tick_budget_exhausted;
            ++out_stats.skipped_budget;
            continue;
        }

        const auto resolve_start = std::chrono::steady_clock::now();
        auto* script = rt.get_module(call.module);
        if (!script) {
            out_stats.dispatch_overhead_ns += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - resolve_start)
                    .count());
            out_status[i] = SimScriptStatus::missing;
            ++out_stats.missing;
            continue;
        }
        auto* bc = rt.get_or_compile_module(script);
        const auto* fn = bc ? bc->get_function(call.function) : nullptr;
        if (!bc || !fn) {
            out_stats.dispatch_overhead_ns += static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - resolve_start)
                    .count());
            out_status[i] = SimScriptStatus::missing;
            ++out_stats.missing;
            continue;
        }

        args.clear();
        if (fn->param_count >= 1) {
            args.push_back(make_script_object_arg(rt, call.self));
        }
        if (fn->param_count >= 2) {
            args.push_back(make_script_object_arg(rt, call.other));
        }

        const uint64_t call_gas_limit = std::min(per_call_cap, remaining_tick_gas);
        const auto exec_start = std::chrono::steady_clock::now();
        out_stats.dispatch_overhead_ns += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(exec_start - resolve_start).count());

        nw::smalls::Runtime::ScopedScriptParams scoped_params{rt, call.params};
        const auto res = rt.execute_compiled(bc, fn, args, call_gas_limit);

        const auto exec_end = std::chrono::steady_clock::now();
        out_stats.vm_exec_ns += static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(exec_end - exec_start).count());

        ++out_stats.dispatched;
        const uint64_t used = std::min(res.gas_used, call_gas_limit);
        out_stats.total_gas_used += used;
        remaining_tick_gas = (used >= remaining_tick_gas) ? 0 : (remaining_tick_gas - used);

        if (res.ok()) {
            out_status[i] = SimScriptStatus::ok;
            ++out_stats.succeeded;
            if (attacks && (call.kind == SimScriptKind::creature_heartbeat || call.kind == SimScriptKind::creature_event)
                && fn->return_type != smalls::invalid_type_id && fn->return_type != rt.void_type()) {
                // Resolve only after compilation, which may have imported core.combat.
                if (attack_type == smalls::invalid_type_id) { attack_type = rt.type_id("core.combat.AttackTarget"); }
                if (fn->return_type == attack_type && res.value.data.oval.type == ObjectType::creature) {
                    attacks->push_back({call.self, res.value.data.oval, call.area});
                }
            }
        } else if (res.gas_exhausted) {
            out_status[i] = SimScriptStatus::gas_exhausted;
            ++out_stats.gas_exhausted;
            LOG_F(WARNING, "[sim/scripts] script '{}.{}' hit gas limit ({}/{})",
                call.module, call.function, res.gas_used, call_gas_limit);
        } else {
            out_status[i] = SimScriptStatus::runtime_error;
            ++out_stats.errors;
            LOG_F(WARNING, "[sim/scripts] script '{}.{}' failed: {}",
                call.module, call.function, res.error_message);
        }
    }

    return true;
}

uint64_t step_sim_gc(nw::smalls::Runtime& rt, const SimScriptBudget& budget,
    SimGcHistogram& histogram)
{
    auto* gc = rt.gc();
    if (!gc) {
        return 0;
    }

    const size_t work_budget = budget.gc_work_budget > 0
        ? budget.gc_work_budget
        : sim_default_gc_work_budget;

    // Check minor collection BEFORE is_marking(): GarbageCollector::collect_minor_step
    // sets phase_ = GCPhase::mark_incremental while stepping a minor cycle.
    const bool minor_active = gc->is_minor_collecting();
    if (minor_active) {
        auto cfg = gc->config();
        cfg.minor_step_time_budget_us = budget.gc_step_time_budget_us;
        gc->set_config(cfg);

        const auto t0 = std::chrono::steady_clock::now();
        gc->collect_minor_step(work_budget);
        const uint64_t pause_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        histogram.record(pause_ns, false);
        return pause_ns;
    }

    if (gc->is_marking()) {
        const auto t0 = std::chrono::steady_clock::now();
        if (gc->mark_step(work_budget)) {
            gc->finish_major_gc();
        }
        const uint64_t pause_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        histogram.record(pause_ns, true);
        return pause_ns;
    }

    // Trigger a new minor cycle from actual young-generation pressure (young_bytes),
    // not total live heap alloc_count (which includes permanent old-gen startup globals).
    const bool minor_due = (budget.gc_minor_trigger_bytes > 0 && rt.heap_.young_bytes() >= budget.gc_minor_trigger_bytes)
        || (budget.gc_minor_trigger_allocs > 0 && rt.heap_.young_bytes() > 0 && rt.heap_.alloc_count() >= budget.gc_minor_trigger_allocs);

    if (minor_due) {
        auto cfg = gc->config();
        cfg.minor_step_time_budget_us = budget.gc_step_time_budget_us;
        gc->set_config(cfg);

        const auto t0 = std::chrono::steady_clock::now();
        gc->collect_minor_step(work_budget);
        const uint64_t pause_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        histogram.record(pause_ns, false);
        return pause_ns;
    }

    if (budget.gc_major_trigger_bytes > 0 && rt.heap_.old_bytes() >= budget.gc_major_trigger_bytes) {
        const auto t0 = std::chrono::steady_clock::now();
        gc->start_major_gc();
        const uint64_t pause_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - t0)
                .count());
        histogram.record(pause_ns, true);
        return pause_ns;
    }

    return 0;
}

SimGcSummary summarize_sim_gc_histogram(const SimGcHistogram& histogram)
{
    SimGcSummary out;
    out.total_steps = histogram.total_steps;
    out.minor_steps = histogram.minor_steps;
    out.major_steps = histogram.major_steps;
    out.sample_count = histogram.count;
    out.max_ns = histogram.max_pause_ns;
    out.total_ns = histogram.total_pause_ns;
    if (histogram.count == 0) {
        return out;
    }

    std::vector<uint64_t> sorted;
    sorted.reserve(histogram.count);
    for (size_t i = 0; i < histogram.count; ++i) {
        sorted.push_back(histogram.samples_ns[i]);
    }
    std::sort(sorted.begin(), sorted.end());

    out.p50_ns = percentile_ns(sorted, 0.50);
    out.p95_ns = percentile_ns(sorted, 0.95);
    out.p99_ns = percentile_ns(sorted, 0.99);
    out.max_ns = std::max(out.max_ns, sorted.back());
    return out;
}

} // namespace nw::server

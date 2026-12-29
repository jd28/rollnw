#include "../stdlib.hpp"

#include "../../kernel/Kernel.hpp"

namespace nw::smalls {

void register_core_journal(Runtime& rt)
{
    rt.module("core.journal")
        .function("add_entry", +[](nw::ObjectHandle actor, ScriptString tag, int32_t entry_id, bool allow_override) -> bool {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            if (!hooks.add_entry) {
                return false;
            }
            return hooks.add_entry(hooks.userdata, actor, runtime.get_string_view(tag.ptr), entry_id, allow_override); })
        .function("remove_entry", +[](nw::ObjectHandle actor, ScriptString tag) -> bool {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            if (!hooks.remove_entry) {
                return false;
            }
            return hooks.remove_entry(hooks.userdata, actor, runtime.get_string_view(tag.ptr)); })
        .function("get_entry", +[](nw::ObjectHandle actor, ScriptString tag) -> int32_t {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            if (!hooks.get_entry) {
                return 0;
            }
            return hooks.get_entry(hooks.userdata, actor, runtime.get_string_view(tag.ptr)); })
        .function("is_completed", +[](nw::ObjectHandle actor, ScriptString tag) -> bool {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            if (!hooks.is_completed) {
                return false;
            }
            return hooks.is_completed(hooks.userdata, actor, runtime.get_string_view(tag.ptr)); })
        .function("set_objective", +[](nw::ObjectHandle actor, ScriptString quest, ScriptString name, int32_t scope, int32_t progress, int32_t target, int32_t outcome, bool optional) -> bool {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            return hooks.set_objective && hooks.set_objective(hooks.userdata, actor, runtime.get_string_view(quest.ptr),
                runtime.get_string_view(name.ptr), scope, progress, target, outcome, optional); })
        .function("objective_progress", +[](nw::ObjectHandle actor, ScriptString quest, ScriptString name, int32_t scope) -> int32_t {
            auto& runtime = nw::kernel::runtime();
            const auto& hooks = runtime.journal_script_hooks();
            return hooks.objective_progress ? hooks.objective_progress(hooks.userdata, actor,
                runtime.get_string_view(quest.ptr), runtime.get_string_view(name.ptr), scope) : -1; })
        .finalize();
}

} // namespace nw::smalls

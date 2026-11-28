#include "../stdlib.hpp"

namespace nw::smalls {
void register_core_replication(Runtime& rt)
{
    if (rt.get_native_module("core.replication")) { return; }
    rt.module("core.replication")
        .native_struct<ScriptValidationResult>("Validation")
        .field("status", &ScriptValidationResult::status)
        .field("diagnostic", &ScriptValidationResult::diagnostic)
        .end_struct()
        .finalize();
}
} // namespace nw::smalls

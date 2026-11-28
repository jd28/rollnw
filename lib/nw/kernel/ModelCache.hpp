#pragma once

#include "../model/Mdl.hpp"
#include "Kernel.hpp"

#include <absl/container/flat_hash_map.h>

#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace nw::kernel {

struct ModelPayload {
    std::shared_ptr<nw::model::Mdl> original_;
    uint32_t refcount_ = 0;
    uint64_t resource_generation_ = 0, service_generation_ = 0;
    // release(name) cannot identify the borrowed generation. Keep older parsed
    // sources alive until every pin for this name has been released.
    std::vector<std::shared_ptr<nw::model::Mdl>> retired_;
    bool resident_ = false;
};

struct ModelCache : public Service {
    const static std::type_index type_index;

    ModelCache(MemoryResource* scope);
    // Invalidates legacy raw borrows; shared leases keep their sources alive.
    void clear();

    // Shared-source batch for synchronous consumers. Same independent-row and
    // capacity rules as load_models, without name pins/manual release. Current
    // sources stay cached; leases keep older sources alive across publication or
    // clear. Release all leases before kernel/service allocator teardown.
    bool acquire_models(std::span<const StringView> names, std::span<std::shared_ptr<const model::Mdl>> output);
    std::shared_ptr<const model::Mdl> acquire(StringView resref);

    // Preload and retain successful rows until clear/service teardown, even
    // when the last legacy name pin is released. Uses the same parsing and
    // generation checks as acquire_models; failures are independent rows and
    // return false overall. No external lease or manual release is required.
    bool retain_models(std::span<const StringView> names);

    // Owner-thread batch acquisition. Capacity mismatch leaves outputs/pins
    // untouched. Otherwise each output receives a current-generation model or
    // null; false means at least one row failed. Every successful row (including
    // duplicates) owns one name pin and must be released even on partial failure.
    // Empty/overlong names, missing/invalid bytes and exhausted pin counts fail
    // that row. Demand/parse/allocation failures are logged and do not replace
    // existing models or acquire a pin. Names are borrowed for the call.
    // Returned pointers survive registry publication until their corresponding
    // release, clear or service teardown. This cache never performs network IO.
    bool load_models(std::span<const StringView> names, std::span<model::Mdl*> output);
    void release_models(std::span<const StringView> names);
    model::Mdl* load(StringView resref);
    void release(StringView resref);

    /// Log service stats, if the service wants.
    nlohmann::json stats() const override;

    absl::flat_hash_map<String, ModelPayload> map_;
};

ModelCache& models();

} // namespace nw::kernel

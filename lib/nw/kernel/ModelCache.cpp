#include "ModelCache.hpp"

#include "../log.hpp"
#include "../resources/ResourceManager.hpp"
#include "Kernel.hpp"

#include <nlohmann/json.hpp>

#include <limits>
#include <type_traits>

namespace nw::kernel {

const std::type_index ModelCache::type_index{typeid(ModelCache)};

ModelCache::ModelCache(MemoryResource* scope)
    : Service(scope)
{
}

void ModelCache::clear()
{
    map_.clear();
}

namespace {
template <typename Output>
bool acquire_models_impl(ModelCache& cache, std::span<const StringView> names, std::span<Output> output)
{
    constexpr bool legacy_pin = std::is_same_v<Output, model::Mdl*>;
    if (names.size() != output.size()) { return false; }
    bool complete = true;
    for (size_t index = 0; index < names.size(); ++index) {
        output[index] = nullptr;
        const auto name = names[index];
        try {
            if (name.empty() || name.size() > Resref::maximum_size) {
                LOG_F(ERROR, "Invalid model resource name length: {}", name.size());
                complete = false;
                continue;
            }
            const auto resource_generation = nw::kernel::resman().generation();
            const auto service_generation = services().generation();
            auto found = cache.map_.find(name);
            if (found != cache.map_.end()) {
                auto& cached = found->second;
                if (legacy_pin && cached.refcount_ == std::numeric_limits<uint32_t>::max()) {
                    LOG_F(ERROR, "Model reference count exhausted: {}", name);
                    complete = false;
                    continue;
                }
                if (cached.resource_generation_ == resource_generation
                    && cached.service_generation_ == service_generation) {
                    if constexpr (legacy_pin) {
                        ++cached.refcount_;
                        output[index] = cached.original_.get();
                    } else {
                        output[index] = cached.original_;
                    }
                    continue;
                }
            }

            auto data = nw::kernel::resman().demand({name, nw::ResourceType::mdl});
            if (data.bytes.size() == 0) {
                LOG_F(ERROR, "Failed to find model: {}", name);
                complete = false;
                continue;
            }
            auto source = std::make_shared<nw::model::Mdl>(std::move(data));
            if (!source->valid()) {
                LOG_F(ERROR, "Failed to parse model: {}", name);
                complete = false;
                continue;
            }
            if (found == cache.map_.end()) {
                found = cache.map_.emplace(String{name}, ModelPayload{std::move(source), legacy_pin ? 1u : 0u, resource_generation, service_generation, {}}).first;
            } else {
                auto& cached = found->second;
                // Allocation happens before the noexcept ownership moves. Failed
                // replacement leaves current/retired sources and pins intact.
                if (cached.refcount_ != 0) { cached.retired_.push_back(std::move(cached.original_)); }
                cached.original_ = std::move(source);
                cached.resource_generation_ = resource_generation;
                cached.service_generation_ = service_generation;
                if constexpr (legacy_pin) { ++cached.refcount_; }
            }
            if constexpr (legacy_pin) {
                output[index] = found->second.original_.get();
            } else {
                output[index] = found->second.original_;
            }
        } catch (const std::exception& error) {
            LOG_F(ERROR, "Failed to load model '{}': {}", name, error.what());
        }
        complete &= output[index] != nullptr;
    }
    return complete;
}

} // namespace

bool ModelCache::load_models(std::span<const StringView> names, std::span<model::Mdl*> output)
{
    return acquire_models_impl(*this, names, output);
}

bool ModelCache::acquire_models(std::span<const StringView> names, std::span<std::shared_ptr<const model::Mdl>> output)
{
    return acquire_models_impl(*this, names, output);
}

std::shared_ptr<const model::Mdl> ModelCache::acquire(StringView resref)
{
    std::shared_ptr<const model::Mdl> result;
    acquire_models(std::span{&resref, 1}, std::span{&result, 1});
    return result;
}

bool ModelCache::retain_models(std::span<const StringView> names)
{
    std::vector<std::shared_ptr<const model::Mdl>> sources(names.size());
    const bool complete = acquire_models(names, sources);
    for (size_t i = 0; i < names.size(); ++i) {
        if (sources[i]) { map_.at(names[i]).resident_ = true; }
    }
    return complete;
}

void ModelCache::release_models(std::span<const StringView> names)
{
    for (const auto name : names) {
        const auto found = map_.find(name);
        if (found == map_.end() || found->second.refcount_ == 0) { continue; }
        auto& cached = found->second;
        if (cached.refcount_ > 1) {
            --cached.refcount_;
        } else if (cached.resident_) {
            cached.refcount_ = 0;
            cached.retired_.clear();
        } else {
            map_.erase(found);
        }
    }
}

model::Mdl* ModelCache::load(StringView resref)
{
    model::Mdl* result = nullptr;
    load_models(std::span{&resref, 1}, std::span{&result, 1});
    return result;
}

void ModelCache::release(StringView resref)
{
    release_models(std::span{&resref, 1});
}

ModelCache& models()
{
    auto res = services().get_mut<ModelCache>();
    if (!res) {
        throw std::runtime_error("kernel: unable to load model cache service");
    }
    return *res;
}

nlohmann::json ModelCache::stats() const
{
    nlohmann::json j;
    j["model cache"] = {};
    return j;
}

} // namespace nw::kernel

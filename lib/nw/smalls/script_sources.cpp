#include "script_sources.hpp"

#include "../util/error_context.hpp"
#include "Bytecode.hpp"
#include "Smalls.hpp"
#include "runtime.hpp"

#include <algorithm>

namespace nw::smalls {

bool Runtime::describe_script_sources(std::span<const StringView> roots,
    ScriptSources& output, std::string& error) const
{
    ERRARE("[smalls/sources] roots {} limit {}", roots.size(), script_sources_modules_limit);
    try {
        {
            ERRARE("[smalls/sources] first evicted module '{}'", StringView{script_sources_evicted_module_});
            require_with_context(script_sources_evicted_module_.empty(), "Script sources require a fresh Runtime after module eviction");
        }
        require_with_context(roots.size() <= script_sources_modules_limit, "Script source roots exceed 4096");
        ScriptSources staged;
        Vector<StringView> names, root_names;
        absl::flat_hash_set<StringView> visited;
        size_t owned_bytes = 0, edges = 0;
        auto charge = [&](size_t bytes) {
            ERRARE("[smalls/sources] owned bytes {} adding {} limit {}", owned_bytes, bytes, script_sources_bytes_limit);
            require_with_context(bytes <= script_sources_bytes_limit - owned_bytes, "Script source metadata exceeds 1 MiB");
            owned_bytes += bytes;
        };
        auto enqueue = [&](StringView name) -> StringView {
            ERRARE("[smalls/sources] module '{}' name bytes {} modules {} limit {}",
                name.substr(0, 256), name.size(), names.size(), script_sources_modules_limit);
            require_with_context(!name.empty() && name.size() <= 256 && name.find('\0') == StringView::npos,
                "Script source names require 1..256 bytes without NUL");
            const auto found = modules_.find(normalize_module_name(name));
            require_with_context(found != modules_.end() && found->second, "Script source module is not loaded");
            const StringView canonical = found->first;
            if (visited.contains(canonical)) { return canonical; }
            require_with_context(names.size() < script_sources_modules_limit, "Script source closure exceeds 4096 modules");
            charge(sizeof(ScriptSourceRow) + canonical.size());
            visited.insert(canonical);
            names.push_back(canonical);
            return canonical;
        };

        for (size_t i = 0; i < roots.size(); ++i) {
            ERRARE("[smalls/sources] root {}", i);
            root_names.push_back(enqueue(roots[i]));
        }
        std::ranges::sort(root_names);
        root_names.erase(std::unique(root_names.begin(), root_names.end()), root_names.end());
        charge(root_names.size() * sizeof(uint32_t));

        // Existing cache keys and Script pointers are borrowed only within this
        // owner-thread call. Discovery is iterative; all output edges are indices.
        for (size_t i = 0; i < names.size(); ++i) {
            auto* const script = modules_.find(names[i])->second;
            ERRARE("[smalls/sources] inspect '{}' errors {} dependencies {} total edges {} limit {}",
                names[i], script->errors(), script->dependencies().size(), edges, script_sources_edges_limit);
            require_with_context(script->name() == names[i], "Cached script name changed");
            require_with_context(script->errors() == 0, "Script source has diagnostics errors");
            const auto compiled = bytecode_cache_.find(script);
            require_with_context(compiled != bytecode_cache_.end() && compiled->second
                    && compiled->second->verification_passed && compiled->second->external_refs_resolved,
                "Script source has no verified compiled module");
            const auto& dependencies = script->dependencies();
            require_with_context(dependencies.size() <= script_sources_edges_limit - edges,
                "Script source closure exceeds 65536 dependency edges");
            edges += dependencies.size();
            charge(dependencies.size() * sizeof(uint32_t));
            for (size_t j = 0; j < dependencies.size(); ++j) {
                ERRARE("[smalls/sources] import {}", j);
                enqueue(dependencies[j]);
            }
        }

        std::ranges::sort(names);
        auto index_of = [&](StringView name) {
            const auto canonical = normalize_module_name(name);
            const auto found = std::lower_bound(names.begin(), names.end(), StringView{canonical});
            require_with_context(found != names.end() && *found == canonical, "Script dependency is outside captured closure");
            return static_cast<uint32_t>(found - names.begin());
        };
        staged.scripts.reserve(names.size());
        staged.roots.reserve(root_names.size());
        staged.dependencies.reserve(edges);
        for (const auto name : names) {
            const auto* script = modules_.find(name)->second;
            staged.scripts.push_back({std::string{name}, script->source_receipt(),
                static_cast<uint32_t>(staged.dependencies.size()), static_cast<uint32_t>(script->dependencies().size())});
            for (const auto& dependency : script->dependencies()) {
                staged.dependencies.push_back(index_of(dependency));
            }
        }
        for (const auto name : root_names) {
            staged.roots.push_back(index_of(name));
        }
        output = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

} // namespace nw::smalls

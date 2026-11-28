#pragma once

#include <nw/server/propset_replica.hpp>

namespace propset_test {
inline nw::server::PropsetManifestView manifest(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::smalls;
    PropsetManifestView result{{456, 1, 12}, {456, 9, {{"remote.State", ObjectType::creature, {
                                                                                                  {"awake", PropsetPrimitive::boolean, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "bool"}}},
                                                                                                  {"history", PropsetPrimitive::integer, PropsetFieldShape::dynamic_array, 0, 65536, {{PropsetTypeKind::newtype, "remote.Token"}, {PropsetTypeKind::primitive, "int"}}},
                                                                                                  {"phase", PropsetPrimitive::real, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "float"}}},
                                                                                              }}}}};
    if (large) {
        PropsetSchema extra{"remote.Wide", ObjectType::creature, {}};
        for (uint32_t i = 0; i < 1000; ++i) {
            extra.fields.push_back({"field_" + std::to_string(10000 + i) + std::string(32, 'x'),
                PropsetPrimitive::integer, PropsetFieldShape::scalar, 1, 1, {{PropsetTypeKind::primitive, "int"}}});
        }
        result.manifest.schemas.push_back(std::move(extra));
    }
    return result;
}
inline nw::server::PropsetBaselineView baseline(bool large = false)
{
    using namespace nw;
    using namespace nw::server;
    using namespace nw::smalls;
    const ObjectHandle owner{ObjectID{2}, ObjectType::creature, 1};
    PropsetBaselineView result{{456, 2, 12}, {456, 9, 12, {
                                                              {{owner, 1, 1}, PropsetPrimitive::boolean, true, 1, 0, 0, 1},
                                                              {{owner, 1, 2}, PropsetPrimitive::integer, true, 3, 0, 0, 3},
                                                              {{owner, 1, 3}, PropsetPrimitive::real, true, 1, 0, 0, 1},
                                                          },
                                                 {-3, 7, 7}, {-0.0f}, {1}}};
    if (large) {
        auto& data = result.baseline;
        data.fields.clear();
        data.integers.clear();
        data.reals.clear();
        data.booleans.clear();
        for (uint32_t i = 0; i < 128; ++i) {
            const PropsetGrantedField target{{ObjectID{2 + i / 8}, ObjectType::creature, 1}, 1, 2};
            data.fields.push_back({target, PropsetPrimitive::integer, true, 1024, (i % 8) * 128, i * 128, 128});
            for (uint32_t j = 0; j < 128; ++j) {
                data.integers.push_back(static_cast<int32_t>(i * 128 + j));
            }
        }
    }
    return result;
}
inline nw::server::PropsetCaptureRequest request(bool large = false)
{
    using namespace nw::server;
    PropsetCaptureRequest result{456, 9, 12, {}};
    for (const auto& row : baseline(large).baseline.fields) {
        result.fields.push_back({row.target, row.first, row.target.field == 2 ? 128u : 1u});
    }
    return result;
}
inline nw::server::ViewTransferKey manifest_key()
{
    return {nw::server::ViewKind::propset_manifest, manifest().context};
}
inline nw::server::ViewTransferKey baseline_key()
{
    return {nw::server::ViewKind::propset_baseline, baseline().context};
}
} // namespace propset_test

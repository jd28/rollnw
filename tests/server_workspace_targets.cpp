#include <nw/kernel/Kernel.hpp>
#include <nw/objects/Area.hpp>
#include <nw/objects/Creature.hpp>
#include <nw/objects/ObjectManager.hpp>
#include <nw/server/workspace_targets.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>

namespace {
using namespace nw;
using namespace nw::server;

class WorkspaceTargets : public ::testing::Test {
protected:
    ObjectHandle area{}, creature{};
    std::vector<ObjectHandle> owned;
    WorkspaceBindings bindings;
    WorkspaceEditGrant grant{{std::string(64, 'a'), 99, 7, std::string(64, 'b')}, 17, true, 3, {10, 20}};
    std::string error;

    void SetUp() override
    {
        auto& objects = kernel::objects();
        auto* a = objects.make<Area>();
        ASSERT_NE(a, nullptr);
        area = a->handle();
        owned.push_back(area);
        auto* c = objects.make<Creature>();
        ASSERT_NE(c, nullptr);
        creature = c->handle();
        owned.push_back(creature);
        const std::array rows{WorkspaceObjectBinding{area, 10, {5, 1, 1}}, WorkspaceObjectBinding{creature, 20, {1, 3, 8}}};
        ASSERT_TRUE(bind_workspace_objects(objects, grant.context.world, rows, bindings, error)) << error;
    }
    void TearDown() override
    {
        for (auto handle : owned) {
            const auto* object = kernel::objects().get_object_base(handle);
            if (object && object->handle() == handle) { kernel::objects().destroy(handle); }
        }
    }
    WorkspaceEditRequest request() const
    {
        WorkspaceEditRequest result;
        result.context = grant.context;
        result.stream = grant.stream;
        result.sequence = 1;
        result.texts = {{creature, WorkspaceTextField::creature_first_name, 3, 0, false, true, "First"},
            {creature, WorkspaceTextField::creature_last_name, 8, 0, false, true, "Last"},
            {area, WorkspaceTextField::area_name, 5, 0, false, true, "Area"}};
        return result;
    }
    bool resolve(const WorkspaceEditRequest& input, WorkspaceAdmission& output)
    {
        return resolve_workspace_targets(kernel::objects(), bindings, grant, input, output, error);
    }
};

TEST_F(WorkspaceTargets, IndependentFieldsResolveToExactNativeObjectsAndCanonicalIntent)
{
    const auto input = request();
    WorkspaceAdmission admitted;
    ASSERT_TRUE(resolve(input, admitted)) << error;
    ASSERT_EQ(admitted.bindings.size(), 3u);
    EXPECT_EQ(admitted.bindings[0], admitted.bindings[1]);
    EXPECT_NE(admitted.bindings[0], admitted.bindings[2]);
    for (size_t i = 0; i < input.texts.size(); ++i) {
        EXPECT_EQ(bindings.objects[admitted.bindings[i]].object, input.texts[i].object);
    }
    WorkspaceRequest expected;
    ASSERT_TRUE(identify_workspace_requests(std::span{&input, 1}, std::span{&expected, 1}));
    EXPECT_EQ(admitted.request.digest, expected.digest);
    EXPECT_EQ(admitted.request.stream, grant.stream);
    EXPECT_EQ(admitted.request.sequence, 1);
}

TEST_F(WorkspaceTargets, GrantAndContextChangesRejectTheWholeBatch)
{
    const auto trusted = grant;
    const auto input = request();
    for (int variation = 0; variation < 7; ++variation) {
        grant = trusted;
        WorkspaceAdmission admitted;
        ASSERT_TRUE(resolve(input, admitted));
        if (variation == 0) { grant.can_edit = false; }
        if (variation == 1) { ++grant.context.world; }
        if (variation == 2) { ++grant.context.grant_generation; }
        if (variation == 3) { grant.context.schema_digest[0] = 'c'; }
        if (variation == 4) { grant.context.store_token[0] = 'c'; }
        if (variation == 5) { ++grant.stream; }
        if (variation == 6) { grant.operations = 2; }
        EXPECT_FALSE(resolve(input, admitted)) << variation;
        EXPECT_TRUE(admitted.bindings.empty());
        EXPECT_TRUE(admitted.request.digest.empty());
        EXPECT_FALSE(error.empty());
    }
}

TEST_F(WorkspaceTargets, DocumentsAndVersionsAreCheckedWithoutPartialAdmission)
{
    WorkspaceAdmission admitted;
    auto input = request();
    ++input.texts.back().version;
    EXPECT_FALSE(resolve(input, admitted));
    EXPECT_TRUE(admitted.bindings.empty());
    input = request();
    grant.documents = {20}; // Both creature rows pass before the denied area.
    EXPECT_FALSE(resolve(input, admitted));
    EXPECT_TRUE(admitted.bindings.empty());
    grant.documents = {20, 10};
    EXPECT_FALSE(resolve(input, admitted));
    grant.documents = {10, 20, 20};
    EXPECT_FALSE(resolve(input, admitted));
}

TEST_F(WorkspaceTargets, StrrefsUseTheSameFieldConflictUnits)
{
    auto input = request();
    input.operation = WorkspaceOperation::text_strrefs;
    input.texts.clear();
    input.strrefs = {{creature, WorkspaceTextField::creature_first_name, 3, UINT32_MAX},
        {area, WorkspaceTextField::area_name, 5, 1234}};
    WorkspaceAdmission admitted;
    ASSERT_TRUE(resolve(input, admitted)) << error;
    EXPECT_EQ(admitted.bindings.size(), 2u);
    ++input.strrefs[0].version;
    EXPECT_FALSE(resolve(input, admitted));
    EXPECT_TRUE(admitted.bindings.empty());
}

TEST_F(WorkspaceTargets, ExhaustedFieldVersionsCannotWrap)
{
    auto input = request();
    input.texts.resize(1);
    input.texts[0].version = INT64_MAX;
    for (auto& row : bindings.objects) {
        if (row.object == creature) { row.field_versions[1] = INT64_MAX; }
    }
    WorkspaceAdmission admitted;
    EXPECT_FALSE(resolve(input, admitted));
    EXPECT_TRUE(error.starts_with("Workspace field version exhausted\n")) << error;
    EXPECT_NE(error.find("actual_version=9223372036854775807"), error.npos);
    EXPECT_NE(error.find("object=" + std::to_string(creature.to_ull())), error.npos);
    EXPECT_TRUE(admitted.bindings.empty());
}

TEST_F(WorkspaceTargets, ForgedTypeCannotReuseAnotherNativeObjectSlot)
{
    auto forged = creature;
    forged.type = ObjectType::area;
    // Both native lookup and workspace admission reject forged object types.
    EXPECT_EQ(kernel::objects().get_object_base(forged), nullptr);
    const auto old = bindings;
    const WorkspaceObjectBinding row{forged, 20};
    EXPECT_FALSE(bind_workspace_objects(kernel::objects(), 100, std::span{&row, 1}, bindings, error));
    EXPECT_EQ(bindings.world, old.world);
    EXPECT_EQ(bindings.objects.size(), old.objects.size());

    // Defense in depth even if a trusted caller supplied a corrupt binding table.
    bindings.objects = {row};
    auto input = request();
    input.texts = {{forged, WorkspaceTextField::area_name, 1, 0, false, true, "Forged"}};
    WorkspaceAdmission admitted;
    EXPECT_FALSE(resolve(input, admitted));
    EXPECT_TRUE(admitted.bindings.empty());
}

TEST_F(WorkspaceTargets, DestroyedAndReusedSlotsDoNotAdmitOldHandles)
{
    const auto old_request = request();
    kernel::objects().destroy(creature);
    auto* replacement = kernel::objects().make<Creature>();
    ASSERT_NE(replacement, nullptr);
    const auto fresh = replacement->handle();
    owned.push_back(fresh);
    EXPECT_EQ(fresh.id, creature.id);
    EXPECT_NE(fresh, creature);
    WorkspaceAdmission admitted;
    EXPECT_FALSE(resolve(old_request, admitted));
    EXPECT_TRUE(admitted.bindings.empty());
    const std::array rows{WorkspaceObjectBinding{area, 10, {5, 1, 1}}, WorkspaceObjectBinding{fresh, 20, {1, 3, 8}}};
    ASSERT_TRUE(bind_workspace_objects(kernel::objects(), grant.context.world, rows, bindings, error));
    auto current = old_request;
    current.texts[0].object = fresh;
    current.texts[1].object = fresh;
    EXPECT_TRUE(resolve(current, admitted)) << error;
    EXPECT_FALSE(resolve(old_request, admitted));
}

TEST_F(WorkspaceTargets, InvalidBindingPublicationPreservesThePreviousTable)
{
    const auto old = bindings;
    auto check = [&](std::vector<WorkspaceObjectBinding> rows) {
        EXPECT_FALSE(bind_workspace_objects(kernel::objects(), 100, rows, bindings, error));
        EXPECT_EQ(bindings.world, old.world);
        ASSERT_EQ(bindings.objects.size(), old.objects.size());
        for (size_t i = 0; i < old.objects.size(); ++i) {
            EXPECT_EQ(bindings.objects[i].object, old.objects[i].object);
            EXPECT_EQ(bindings.objects[i].document, old.objects[i].document);
            EXPECT_EQ(bindings.objects[i].field_versions, old.objects[i].field_versions);
        }
    };
    auto rows = old.objects;
    rows.push_back(rows[0]);
    check(rows);
    rows = old.objects;
    rows[0].document = 0;
    check(rows);
    rows = old.objects;
    rows[0].field_versions[0] = 0;
    check(rows);
    rows[0].field_versions[0] = UINT64_MAX;
    check(rows);
    EXPECT_FALSE(bind_workspace_objects(kernel::objects(), 0, old.objects, bindings, error));
    EXPECT_EQ(bindings.world, old.world);
}

TEST_F(WorkspaceTargets, NewIncarnationFencesOldBindingsAndHistoryNeedsItsOwnAuthority)
{
    WorkspaceAdmission admitted;
    const auto old = request();
    ++bindings.world;
    EXPECT_FALSE(resolve(old, admitted));
    --bindings.world;
    auto undo = old;
    undo.texts.clear();
    undo.operation = WorkspaceOperation::undo;
    undo.history = 1;
    grant.operations = 15;
    EXPECT_FALSE(resolve(undo, admitted));
    undo.operation = WorkspaceOperation::redo;
    EXPECT_FALSE(resolve(undo, admitted));
}
} // namespace

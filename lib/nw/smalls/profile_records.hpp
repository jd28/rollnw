#pragma once

#include "../objects/ObjectHandle.hpp"
#include "profile_previews.hpp"
#include "propset_views.hpp"
#include "record_snapshot.hpp"

namespace nw::smalls {

constexpr size_t profile_record_parameters_limit = 3;

// Compiled selected-profile declarations, owned for one Runtime generation.
// Sources are trusted detached objects supplied by host resource preparation.
struct ProfileResourcePreparation {
    std::string name, source, schema_name, field_name;
    TypeID schema = invalid_type_id;
    uint32_t field = 0;
};

// Action index belongs to the receiving Runtime's compiled declarations.
// Ranges partition the host-resolved source batch in selection order.
struct ProfileResourceSelection {
    ObjectHandle owner{};
    uint32_t action = 0, first = 0, count = 0;
};

// Owned derived candidates, valid only for the producing propset generation.
// No grants or field revisions: combined admission supplies those separately.
struct ProfileRecordCandidate {
    ObjectHandle owner{};
    TypeID schema = invalid_type_id;
    uint32_t field = 0;
    uint64_t generation = 0;
    RecordPage expected, desired;
};

// Selected-profile typed information metadata. Source and reflected field
// indices are server-local; schema owns zero-row columns, never VM storage.
struct ProfileRecordView {
    std::string name, source;
    std::vector<uint32_t> fields;
    std::vector<std::string> parameters;
    PropsetClient clients = PropsetClient::shared;
    RecordPage schema;
    uint8_t context_parameters = 0; // Optional parent, container root, preview context; 0..3, server-local.
    bool operator==(const ProfileRecordView&) const = default;
};

struct ProfileRecordSelection {
    ObjectHandle object{};
    std::string view;
    PropsetClient client = PropsetClient::game;
    std::vector<int32_t> arguments;
    ObjectHandle parent{};         // Host-admitted context, never a client-selected argument.
    ObjectHandle container_root{}; // Outermost admitted container, not the Area scope.
    ProfilePreviewContext preview; // Host-admitted borrowed rows, never client arguments.
    bool operator==(const ProfileRecordSelection&) const = default;
};

} // namespace nw::smalls

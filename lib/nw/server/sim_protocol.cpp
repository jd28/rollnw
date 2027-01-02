#include "sim_protocol.hpp"

#include "../gameplay/actions.hpp"
#include "../objects/scale.hpp"
#include "protocol.hpp"
#include "view_protocol_internal.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace nw::server {
namespace {

constexpr size_t rnsc_header_bytes = 20;
constexpr size_t rnsc_row_bytes = 52;

constexpr size_t rnsp_header_bytes = 40;
constexpr size_t rnsp_row_bytes = 44;
constexpr size_t rnsp_scale_bytes = 12;
constexpr size_t rnsp_cast_bytes = 13;
constexpr size_t rnsp_effect_bytes = 12;
constexpr size_t rnsp_spell_bytes = 5;

bool valid_active_spells(std::span<const ActiveSpell> rows)
{
    if (rows.empty() || rows.size() > active_spell_limit) { return false; }
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.spell < 0 || !row.percent || row.percent > 100
            || std::ranges::find(rows.first(i), row.spell, &ActiveSpell::spell) != rows.begin() + i) { return false; }
    }
    return true;
}

bool valid_effect_visuals(std::span<const EffectVisual> rows)
{
    if (rows.empty() || rows.size() > effect_visual_limit) { return false; }
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        if (row.target.type != ObjectType::creature || row.target.id == object_invalid || row.visual < 0
            || std::ranges::find(rows.first(i), row) != rows.begin() + i) { return false; }
    }
    return true;
}

bool valid_cast_pose(const SimPoseWireRow& row, uint64_t tick)
{
    return row.action_kind == static_cast<uint8_t>(gameplay::ActionKind::use_ability)
        && row.item_pose == 0 && row.cast.domain <= 3 && row.cast.ability >= 0
        && row.cast.elapsed_ticks < row.cast.duration_ticks && row.cast.elapsed_ticks <= tick;
}

constexpr size_t rnse_header_bytes = 36;
constexpr size_t rnse_row_bytes = 44;

constexpr size_t rncv_header_bytes = 64;
constexpr size_t rnjv_header_bytes = 36;
constexpr uint8_t sim_conversation_status_max = 9; // Matches gameplay::ConversationStatus::speaker_unavailable

bool valid_conversation_role(uint8_t raw) noexcept
{
    return raw <= static_cast<uint8_t>(SimConversationRole::observer);
}

bool valid_conversation_status(uint8_t raw) noexcept
{
    return raw <= sim_conversation_status_max;
}

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid_command_kind(uint8_t raw) noexcept
{
    return is_valid_command_kind(raw);
}

bool valid_event_kind(uint8_t raw) noexcept
{
    return is_valid_event_kind(raw);
}

void write_u8(std::string& out, uint8_t value)
{
    out.push_back(static_cast<char>(value));
}

void write_u16(std::string& out, uint16_t value)
{
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>((value >> 8) & 0xFFu));
}

void write_u32(std::string& out, uint32_t value)
{
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void write_i32(std::string& out, int32_t value)
{
    write_u32(out, std::bit_cast<uint32_t>(value));
}

void write_u64(std::string& out, uint64_t value)
{
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void write_f32(std::string& out, float value)
{
    write_u32(out, std::bit_cast<uint32_t>(value));
}

struct Reader {
    std::string_view data;
    size_t pos = 0;

    bool read_bytes(char* dst, size_t n) noexcept
    {
        if (n > data.size() - pos) {
            return false;
        }
        std::memcpy(dst, data.data() + pos, n);
        pos += n;
        return true;
    }

    bool read_u8(uint8_t& out) noexcept
    {
        if (pos >= data.size()) {
            return false;
        }
        out = static_cast<uint8_t>(data[pos++]);
        return true;
    }

    bool read_u16(uint16_t& out) noexcept
    {
        if (2u > data.size() - pos) {
            return false;
        }
        const auto b0 = static_cast<uint16_t>(static_cast<uint8_t>(data[pos]));
        const auto b1 = static_cast<uint16_t>(static_cast<uint8_t>(data[pos + 1]));
        pos += 2;
        out = static_cast<uint16_t>(b0 | (b1 << 8));
        return true;
    }

    bool read_u32(uint32_t& out) noexcept
    {
        if (4u > data.size() - pos) {
            return false;
        }
        uint32_t v = 0;
        for (size_t i = 0; i < 4; ++i) {
            v |= static_cast<uint32_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8u);
        }
        pos += 4;
        out = v;
        return true;
    }

    bool read_i32(int32_t& out) noexcept
    {
        uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        out = std::bit_cast<int32_t>(raw);
        return true;
    }

    bool read_u64(uint64_t& out) noexcept
    {
        if (8u > data.size() - pos) {
            return false;
        }
        uint64_t v = 0;
        for (size_t i = 0; i < 8; ++i) {
            v |= static_cast<uint64_t>(static_cast<uint8_t>(data[pos + i])) << (i * 8u);
        }
        pos += 8;
        out = v;
        return true;
    }

    bool read_f32(float& out) noexcept
    {
        uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        out = std::bit_cast<float>(raw);
        return true;
    }

    bool read_string(size_t len, std::string& out)
    {
        if (len > data.size() - pos) {
            return false;
        }
        out.assign(data.data() + pos, len);
        pos += len;
        return true;
    }
};

} // namespace

void append_journal_objective(std::string& wire, const gameplay::JournalObjective& objective)
{
    write_u8(wire, static_cast<uint8_t>(objective.name.size()));
    if (objective.name.empty()) { return; }
    wire.append(objective.name);
    write_u8(wire, static_cast<uint8_t>(objective.scope));
    write_u8(wire, static_cast<uint8_t>(objective.outcome));
    write_u8(wire, objective.optional ? 1 : 0);
    write_u64(wire, objective.party);
    write_u32(wire, objective.progress);
    write_u32(wire, objective.target);
}

bool read_journal_objective(std::string_view data, size_t& offset, gameplay::JournalObjective& objective)
{
    if (offset >= data.size()) { return false; }
    Reader r{data, offset};
    uint8_t length = 0, scope = 0, outcome = 0, optional = 0;
    if (!r.read_u8(length) || length > gameplay::journal_objective_limit) { return false; }
    gameplay::JournalObjective staged;
    if (length) {
        if (!r.read_string(length, staged.name) || !r.read_u8(scope) || !r.read_u8(outcome)
            || !r.read_u8(optional) || optional > 1 || !r.read_u64(staged.party)
            || !r.read_u32(staged.progress) || !r.read_u32(staged.target)) { return false; }
        staged.scope = static_cast<gameplay::JournalScope>(scope);
        staged.outcome = static_cast<gameplay::JournalOutcome>(outcome);
        staged.optional = optional != 0;
        if (!staged.valid()) { return false; }
    }
    objective = std::move(staged);
    offset = r.pos;
    return true;
}

bool encode_sim_commands(std::span<const SimCommandPacket> input,
    std::span<std::string> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim command encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& pkt = input[i];
        if (pkt.commands.empty() || pkt.commands.size() > sim_command_batch_limit) {
            error = "sim command packet count out of range (1..16)";
            return false;
        }

        auto& wire = staged[i];
        wire.reserve(rnsc_header_bytes + pkt.commands.size() * rnsc_row_bytes);
        wire.append("RNSC", 4);
        write_u16(wire, sim_command_wire_version);
        write_u8(wire, pkt.flags);
        write_u8(wire, 0);
        write_u16(wire, static_cast<uint16_t>(pkt.commands.size()));
        write_u16(wire, 0);
        write_u64(wire, pkt.world);

        for (const auto& cmd : pkt.commands) {
            const uint8_t kind = static_cast<uint8_t>(cmd.kind);
            if (!valid_command_kind(kind) || !finite_vec3(cmd.point)) {
                error = "sim command row has invalid kind or non-finite point";
                return false;
            }
            write_u64(wire, cmd.sequence);
            write_u64(wire, cmd.actor.to_ull());
            write_u64(wire, cmd.target.to_ull());
            if (cmd.kind == SimCommandKind::stack_item) {
                write_u64(wire, cmd.stack.destination.to_ull());
                write_u16(wire, cmd.stack.expected);
                write_u16(wire, cmd.stack.quantity);
            } else {
                write_f32(wire, cmd.point.x);
                write_f32(wire, cmd.point.y);
                write_f32(wire, cmd.point.z);
            }
            write_i32(wire, cmd.param0);
            write_i32(wire, cmd.param1);
            write_i32(wire, cmd.param2);
            write_u8(wire, kind);
            write_u8(wire, cmd.flags);
            write_u16(wire, 0);
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_sim_commands(std::span<const std::string_view> input,
    std::span<SimCommandPacket> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim command decode batch size mismatch";
        return false;
    }

    std::vector<SimCommandPacket> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        Reader r{input[i]};
        char magic[4]{};
        uint16_t version = 0;
        uint8_t flags = 0;
        uint8_t pad0 = 0;
        uint16_t count = 0;
        uint16_t pad1 = 0;
        uint64_t world = 0;
        if (!r.read_bytes(magic, 4) || std::memcmp(magic, "RNSC", 4) != 0
            || !r.read_u16(version) || version != sim_command_wire_version
            || !r.read_u8(flags) || !r.read_u8(pad0) || pad0 != 0
            || !r.read_u16(count) || count == 0 || count > sim_command_batch_limit
            || !r.read_u16(pad1) || pad1 != 0
            || !r.read_u64(world)) {
            error = "malformed RNSC header";
            return false;
        }
        const size_t expected_size = rnsc_header_bytes + static_cast<size_t>(count) * rnsc_row_bytes;
        if (input[i].size() != expected_size) {
            error = "RNSC payload length mismatch";
            return false;
        }

        auto& pkt = staged[i];
        pkt.world = world;
        pkt.flags = flags;
        pkt.commands.resize(count);
        for (uint16_t c = 0; c < count; ++c) {
            auto& cmd = pkt.commands[c];
            uint64_t actor_bits = 0;
            uint64_t target_bits = 0;
            uint32_t x = 0, y = 0, z = 0;
            uint8_t kind = 0;
            uint8_t cflags = 0;
            uint16_t reserved = 0;
            if (!r.read_u64(cmd.sequence)
                || !r.read_u64(actor_bits)
                || !r.read_u64(target_bits)
                || !r.read_u32(x)
                || !r.read_u32(y)
                || !r.read_u32(z)
                || !r.read_i32(cmd.param0)
                || !r.read_i32(cmd.param1)
                || !r.read_i32(cmd.param2)
                || !r.read_u8(kind)
                || !r.read_u8(cflags)
                || !r.read_u16(reserved)
                || reserved != 0
                || !valid_command_kind(kind)) {
                error = "malformed RNSC command row";
                return false;
            }
            cmd.actor = ObjectHandle::from_ull(actor_bits);
            cmd.target = ObjectHandle::from_ull(target_bits);
            cmd.kind = static_cast<SimCommandKind>(kind);
            if (cmd.kind == SimCommandKind::stack_item) {
                cmd.stack = {ObjectHandle::from_ull(x | (uint64_t(y) << 32)), uint16_t(z), uint16_t(z >> 16)};
            } else {
                cmd.point = {std::bit_cast<float>(x), std::bit_cast<float>(y), std::bit_cast<float>(z)};
                if (!finite_vec3(cmd.point)) {
                    error = "malformed RNSC command row";
                    return false;
                }
            }
            cmd.flags = cflags;
            cmd.session_index = UINT32_MAX;
            cmd.area_slot = UINT32_MAX;
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool encode_sim_pose_frames(std::span<const SimPoseFrame> input,
    std::span<std::string> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim pose frame encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& frame = input[i];
        if (frame.actors.size() > sim_pose_frame_actor_limit
            || frame.removed.size() > sim_pose_frame_removed_limit) {
            error = "sim pose frame actor/removed count exceeds limit";
            return false;
        }

        uint16_t version = 1;
        size_t casts = 0;
        for (const auto& row : frame.actors) {
            if (row.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)) {
                if (!valid_cast_pose(row, frame.tick)) {
                    error = "invalid casting pose";
                    return false;
                }
                ++casts;
                version = 5;
            } else if (row.cast != SimCastPose{}) {
                error = "cast data on non-casting pose";
                return false;
            } else if (version < 4 && gameplay::is_drink_pose(row.item_pose)) {
                version = 4;
            } else if (version < 3 && row.item_pose) {
                version = 3;
            } else if (version < 2 && row.scale != glm::vec3{1.0f}) {
                version = 2;
            }
        }
        if (!frame.effect_visuals.empty()) {
            if (!valid_effect_visuals(frame.effect_visuals)) {
                error = "invalid RNSP effect visuals";
                return false;
            }
            version = 6;
        }
        if (!frame.active_spells.empty()) {
            if (!valid_active_spells(frame.active_spells)) {
                error = "invalid RNSP active spells";
                return false;
            }
            version = 7;
        }
        const bool scaled = version >= 2;
        auto& wire = staged[i];
        wire.reserve(rnsp_header_bytes + casts * rnsp_cast_bytes + frame.actors.size() * (rnsp_row_bytes + (scaled ? rnsp_scale_bytes : 0))
            + frame.removed.size() * sizeof(uint64_t)
            + (version >= 6 ? 2 + frame.effect_visuals.size() * rnsp_effect_bytes : 0)
            + (version >= 7 ? 1 + frame.active_spells.size() * rnsp_spell_bytes : 0));
        wire.append("RNSP", 4);
        write_u16(wire, version);
        write_u8(wire, frame.flags);
        write_u8(wire, 0);
        write_u64(wire, frame.world);
        write_u64(wire, frame.tick);
        write_u64(wire, frame.area.to_ull());
        write_u32(wire, static_cast<uint32_t>(frame.actors.size()));
        write_u32(wire, static_cast<uint32_t>(frame.removed.size()));

        for (const auto& row : frame.actors) {
            if (!is_valid_scale(row.scale) || !finite_vec3(row.position) || !std::isfinite(row.yaw) || !std::isfinite(row.speed)) {
                error = "sim pose row has invalid transform";
                return false;
            }
            write_u64(wire, row.actor.to_ull());
            write_f32(wire, row.position.x);
            write_f32(wire, row.position.y);
            write_f32(wire, row.position.z);
            write_f32(wire, row.yaw);
            write_f32(wire, row.speed);
            write_u16(wire, row.locomotion);
            write_u16(wire, row.pose_flags);
            write_u8(wire, row.action_kind);
            write_u8(wire, row.action_phase);
            if (row.item_pose && row.item_pose < gameplay::drink_pose_start) {
                error = "invalid item animation cursor";
                return false;
            }
            write_u16(wire, row.item_pose);
            write_i32(wire, row.hp_current);
            write_i32(wire, row.hp_max);
            if (scaled) {
                write_f32(wire, row.scale.x);
                write_f32(wire, row.scale.y);
                write_f32(wire, row.scale.z);
            }
            if (row.cast.ability >= 0) {
                write_u8(wire, row.cast.domain);
                write_i32(wire, row.cast.ability);
                write_u32(wire, row.cast.elapsed_ticks);
                write_u32(wire, row.cast.duration_ticks);
            }
        }

        for (const auto h : frame.removed) {
            write_u64(wire, h.to_ull());
        }
        if (version >= 6) {
            write_u16(wire, static_cast<uint16_t>(frame.effect_visuals.size()));
            for (const auto& row : frame.effect_visuals) {
                write_u64(wire, row.target.to_ull());
                write_i32(wire, row.visual);
            }
        }
        if (version >= 7) {
            write_u8(wire, static_cast<uint8_t>(frame.active_spells.size()));
            for (const auto& row : frame.active_spells) {
                write_i32(wire, row.spell);
                write_u8(wire, row.percent);
            }
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_sim_pose_frames(std::span<const std::string_view> input,
    std::span<SimPoseFrame> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim pose frame decode batch size mismatch";
        return false;
    }

    std::vector<SimPoseFrame> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        Reader r{input[i]};
        char magic[4]{};
        uint16_t version = 0;
        uint8_t flags = 0;
        uint8_t pad = 0;
        uint64_t world = 0;
        uint64_t tick = 0;
        uint64_t area_bits = 0;
        uint32_t actor_count = 0;
        uint32_t removed_count = 0;
        if (!r.read_bytes(magic, 4) || std::memcmp(magic, "RNSP", 4) != 0
            || !r.read_u16(version) || (version < 1 || version > sim_pose_wire_version)
            || !r.read_u8(flags) || !r.read_u8(pad) || pad != 0
            || !r.read_u64(world)
            || !r.read_u64(tick)
            || !r.read_u64(area_bits)
            || !r.read_u32(actor_count) || actor_count > sim_pose_frame_actor_limit
            || !r.read_u32(removed_count) || removed_count > sim_pose_frame_removed_limit) {
            error = "malformed RNSP header";
            return false;
        }
        const size_t expected_size = rnsp_header_bytes
            + static_cast<size_t>(actor_count) * (rnsp_row_bytes + (version >= 2 ? rnsp_scale_bytes : 0))
            + static_cast<size_t>(removed_count) * sizeof(uint64_t);
        const auto extra = (version >= 5 ? actor_count * rnsp_cast_bytes : 0)
            + (version >= 6 ? 2 + effect_visual_limit * rnsp_effect_bytes : 0)
            + (version >= 7 ? 1 + active_spell_limit * rnsp_spell_bytes : 0);
        if (input[i].size() < expected_size || input[i].size() > expected_size + extra) {
            error = "RNSP payload length mismatch";
            return false;
        }

        auto& frame = staged[i];
        frame.world = world;
        frame.tick = tick;
        frame.area = ObjectHandle::from_ull(area_bits);
        frame.flags = flags;
        frame.actors.resize(actor_count);
        for (uint32_t a = 0; a < actor_count; ++a) {
            auto& row = frame.actors[a];
            uint64_t actor_bits = 0;
            if (!r.read_u64(actor_bits)
                || !r.read_f32(row.position.x)
                || !r.read_f32(row.position.y)
                || !r.read_f32(row.position.z)
                || !r.read_f32(row.yaw)
                || !r.read_f32(row.speed)
                || !r.read_u16(row.locomotion)
                || !r.read_u16(row.pose_flags)
                || !r.read_u8(row.action_kind)
                || !r.read_u8(row.action_phase)
                || !r.read_u16(row.item_pose)
                || (row.item_pose && (version < 3 || row.item_pose < gameplay::drink_pose_start || (version < 4 && gameplay::is_drink_pose(row.item_pose))))
                || !r.read_i32(row.hp_current)
                || !r.read_i32(row.hp_max)
                || (version >= 2 && (!r.read_f32(row.scale.x) || !r.read_f32(row.scale.y) || !r.read_f32(row.scale.z) || !is_valid_scale(row.scale)))
                || !finite_vec3(row.position)
                || !std::isfinite(row.yaw)
                || !std::isfinite(row.speed)) {
                error = "malformed RNSP actor row";
                return false;
            }
            row.actor = ObjectHandle::from_ull(actor_bits);
            if (version >= 5 && row.action_phase == static_cast<uint8_t>(gameplay::ActionPhase::casting)
                && (!r.read_u8(row.cast.domain) || !r.read_i32(row.cast.ability)
                    || !r.read_u32(row.cast.elapsed_ticks) || !r.read_u32(row.cast.duration_ticks)
                    || !valid_cast_pose(row, tick))) {
                error = "malformed RNSP casting pose";
                return false;
            }
        }
        frame.removed.resize(removed_count);
        for (uint32_t k = 0; k < removed_count; ++k) {
            uint64_t bits = 0;
            if (!r.read_u64(bits)) {
                error = "malformed RNSP removed handle";
                return false;
            }
            frame.removed[k] = ObjectHandle::from_ull(bits);
        }
        if (version >= 6) {
            uint16_t count = 0;
            if (!r.read_u16(count) || count > effect_visual_limit
                || r.pos + count * rnsp_effect_bytes > input[i].size()) {
                error = "malformed RNSP effect visual count";
                return false;
            }
            frame.effect_visuals.resize(count);
            for (auto& row : frame.effect_visuals) {
                uint64_t bits = 0;
                if (!r.read_u64(bits) || !r.read_i32(row.visual)) {
                    error = "malformed RNSP effect visual";
                    return false;
                }
                row.target = ObjectHandle::from_ull(bits);
            }
            if ((version == 6 || count) && !valid_effect_visuals(frame.effect_visuals)) {
                error = "invalid RNSP effect visuals";
                return false;
            }
        }
        if (version >= 7) {
            uint8_t count = 0;
            if (!r.read_u8(count) || count > active_spell_limit
                || r.pos + count * rnsp_spell_bytes != input[i].size()) {
                error = "malformed RNSP active spell count";
                return false;
            }
            frame.active_spells.resize(count);
            for (auto& row : frame.active_spells) {
                if (!r.read_i32(row.spell) || !r.read_u8(row.percent)) {
                    error = "malformed RNSP active spell";
                    return false;
                }
            }
            if (!valid_active_spells(frame.active_spells)) {
                error = "invalid RNSP active spells";
                return false;
            }
        }
        if (r.pos != input[i].size()) {
            error = "RNSP payload length mismatch";
            return false;
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

static bool valid_drop_rows(const SimEventBatch& batch)
{
    const auto& rows = batch.dropped_items;
    if (rows.objects.empty() || rows.objects.size() > batch.events.size()
        || rows.objects.size() != batch.drop_names.size() || batch.area.type != ObjectType::area
        || !rows.toolset.objects.empty()) { return false; }
    for (size_t i = 0; i < rows.objects.size(); ++i) {
        const auto& row = rows.objects[i];
        if (row.object.type != ObjectType::item || row.models.count == 0 || batch.drop_names[i].empty()
            || !std::ranges::any_of(batch.events, [&](const SimEventRow& event) {
                   return event.kind == SimEventKind::item_transferred && event.target == row.object
                       && event.value0 == static_cast<int32_t>(gameplay::ActionKind::drop);
               })) { return false; }
    }
    return true;
}

bool encode_sim_event_batches(std::span<const SimEventBatch> input,
    std::span<std::string> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim event encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& batch = input[i];
        if (batch.events.empty() || batch.events.size() > sim_event_batch_limit) {
            error = "sim event batch count out of range (1..64)";
            return false;
        }

        auto& wire = staged[i];
        wire.reserve(rnse_header_bytes + batch.events.size() * rnse_row_bytes);
        wire.append("RNSE", 4);
        const bool drops = !batch.dropped_items.objects.empty() || !batch.drop_names.empty();
        write_u16(wire, drops ? sim_event_wire_version : 1);
        write_u8(wire, batch.flags);
        write_u8(wire, 0);
        write_u64(wire, batch.world);
        write_u64(wire, batch.tick);
        write_u64(wire, batch.area.to_ull());
        write_u32(wire, static_cast<uint32_t>(batch.events.size()));

        for (const auto& ev : batch.events) {
            const uint8_t kind = static_cast<uint8_t>(ev.kind);
            if (!valid_event_kind(kind) || !finite_vec3(ev.point)) {
                error = "sim event row has invalid kind or non-finite point";
                return false;
            }
            write_u64(wire, ev.source.to_ull());
            write_u64(wire, ev.target.to_ull());
            write_f32(wire, ev.point.x);
            write_f32(wire, ev.point.y);
            write_f32(wire, ev.point.z);
            write_i32(wire, ev.value0);
            write_i32(wire, ev.value1);
            write_i32(wire, ev.value2);
            write_u8(wire, kind);
            write_u8(wire, ev.status);
            write_u16(wire, ev.flags);
        }
        if (drops) {
            if (!valid_drop_rows(batch)) {
                error = "Invalid RNSE ground items";
                return false;
            }
            try {
                view_wire::Writer writer;
                writer.budget.limit = max_message_bytes - wire.size();
                view_wire::write_ground_items(writer, batch.dropped_items, batch.drop_names);
                wire.append(writer.bytes);
            } catch (const std::exception& ex) {
                error = ex.what();
                return false;
            }
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_sim_event_batches(std::span<const std::string_view> input,
    std::span<SimEventBatch> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim event decode batch size mismatch";
        return false;
    }

    std::vector<SimEventBatch> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        Reader r{input[i]};
        char magic[4]{};
        uint16_t version = 0;
        uint8_t flags = 0;
        uint8_t pad = 0;
        uint64_t world = 0;
        uint64_t tick = 0;
        uint64_t area_bits = 0;
        uint32_t event_count = 0;
        if (!r.read_bytes(magic, 4) || std::memcmp(magic, "RNSE", 4) != 0
            || !r.read_u16(version) || (version != 1 && version != sim_event_wire_version)
            || !r.read_u8(flags) || !r.read_u8(pad) || pad != 0
            || !r.read_u64(world)
            || !r.read_u64(tick)
            || !r.read_u64(area_bits)
            || !r.read_u32(event_count) || event_count == 0 || event_count > sim_event_batch_limit) {
            error = "malformed RNSE header";
            return false;
        }
        const size_t expected_size = rnse_header_bytes + static_cast<size_t>(event_count) * rnse_row_bytes;
        if (input[i].size() < expected_size || input[i].size() > max_message_bytes
            || (version == 1 && input[i].size() != expected_size)) {
            error = "RNSE payload length mismatch";
            return false;
        }

        auto& batch = staged[i];
        batch.world = world;
        batch.tick = tick;
        batch.area = ObjectHandle::from_ull(area_bits);
        batch.flags = flags;
        batch.events.resize(event_count);
        for (uint32_t e = 0; e < event_count; ++e) {
            auto& ev = batch.events[e];
            uint64_t source_bits = 0;
            uint64_t target_bits = 0;
            uint8_t kind = 0;
            if (!r.read_u64(source_bits)
                || !r.read_u64(target_bits)
                || !r.read_f32(ev.point.x)
                || !r.read_f32(ev.point.y)
                || !r.read_f32(ev.point.z)
                || !r.read_i32(ev.value0)
                || !r.read_i32(ev.value1)
                || !r.read_i32(ev.value2)
                || !r.read_u8(kind)
                || !r.read_u8(ev.status)
                || !r.read_u16(ev.flags)
                || !valid_event_kind(kind)
                || !finite_vec3(ev.point)) {
                error = "malformed RNSE event row";
                return false;
            }
            ev.source = ObjectHandle::from_ull(source_bits);
            ev.target = ObjectHandle::from_ull(target_bits);
            ev.kind = static_cast<SimEventKind>(kind);
        }
        if (version == 2) {
            try {
                view_wire::Reader reader{input[i].substr(expected_size)};
                view_wire::read_ground_items(reader, batch.dropped_items, batch.drop_names, event_count);
                if (reader.remaining() || !valid_drop_rows(batch)) {
                    error = "Invalid RNSE ground items";
                    return false;
                }
            } catch (const std::exception& ex) {
                error = ex.what();
                return false;
            }
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool encode_sim_conversation_snapshots(std::span<const SimConversationSnapshot> input,
    std::span<std::string> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim conversation encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& snap = input[i];
        if (!valid_conversation_status(snap.status) || !valid_conversation_role(snap.role)) {
            error = "sim conversation snapshot has invalid status or role";
            return false;
        }
        if (snap.replies.size() > sim_conversation_reply_limit
            || snap.entry_text.size() > sim_conversation_text_limit
            || snap.speaker_tag.size() > sim_conversation_tag_limit
            || snap.sound.size() > sim_conversation_tag_limit) {
            error = "sim conversation snapshot exceeds field length or reply limit";
            return false;
        }

        if (snap.selected_reply != UINT32_MAX && snap.selected_reply >= sim_conversation_reply_limit) {
            error = "invalid RNCV choice";
            return false;
        }
        const bool annotated = snap.selected_reply != UINT32_MAX || std::ranges::any_of(snap.replies, [](const auto& row) {
            return !row.tag.empty() || !row.check.empty() || !row.locked_reason.empty();
        });
        size_t total_bytes = rncv_header_bytes
            + sizeof(uint32_t) + snap.entry_text.size()
            + sizeof(uint16_t) + snap.speaker_tag.size()
            + sizeof(uint16_t) + snap.sound.size();
        for (const auto& reply : snap.replies) {
            if (reply.text.size() > sim_conversation_text_limit
                || reply.speaker_tag.size() > sim_conversation_tag_limit || reply.tag.size() > sim_conversation_tag_limit
                || reply.check.size() > sim_conversation_tag_limit || reply.locked_reason.size() > sim_conversation_tag_limit) {
                error = "sim conversation reply exceeds text or tag limit";
                return false;
            }
            const size_t row_bytes = sizeof(uint32_t)
                + sizeof(uint32_t) + reply.text.size()
                + sizeof(uint16_t) + reply.speaker_tag.size()
                + (annotated ? 3 * sizeof(uint16_t) + reply.tag.size() + reply.check.size() + reply.locked_reason.size() : 0);
            if (row_bytes > sim_conversation_wire_bytes_limit - total_bytes) {
                error = "sim conversation snapshot exceeds wire byte limit";
                return false;
            }
            total_bytes += row_bytes;
        }
        if (total_bytes > sim_conversation_wire_bytes_limit) {
            error = "sim conversation snapshot exceeds wire byte limit";
            return false;
        }

        auto& wire = staged[i];
        wire.reserve(total_bytes);
        wire.append("RNCV", 4);
        write_u16(wire, annotated ? sim_conversation_wire_version : 1);
        write_u8(wire, snap.status);
        write_u8(wire, snap.role);
        write_u8(wire, snap.flags);
        write_u8(wire, 0);
        write_u16(wire, snap.animation);
        write_u32(wire, snap.delay);
        write_u64(wire, snap.world);
        write_u64(wire, snap.tick);
        write_u64(wire, snap.conversation_id);
        write_u64(wire, snap.listener.to_ull());
        write_u64(wire, snap.speaker.to_ull());
        write_u32(wire, snap.entry_node_index);
        write_u16(wire, static_cast<uint16_t>(snap.replies.size()));
        // v1 reserved zero. In v2 a non-zero value is the one-based previous choice.
        write_u16(wire, snap.selected_reply == UINT32_MAX ? 0 : static_cast<uint16_t>(snap.selected_reply + 1));

        write_u32(wire, static_cast<uint32_t>(snap.entry_text.size()));
        wire.append(snap.entry_text);
        write_u16(wire, static_cast<uint16_t>(snap.speaker_tag.size()));
        wire.append(snap.speaker_tag);
        write_u16(wire, static_cast<uint16_t>(snap.sound.size()));
        wire.append(snap.sound);

        for (const auto& reply : snap.replies) {
            write_u32(wire, reply.reply_index);
            write_u32(wire, static_cast<uint32_t>(reply.text.size()));
            wire.append(reply.text);
            write_u16(wire, static_cast<uint16_t>(reply.speaker_tag.size()));
            wire.append(reply.speaker_tag);
            if (annotated) {
                for (std::string_view label : {std::string_view(reply.tag), std::string_view(reply.check), std::string_view(reply.locked_reason)}) {
                    write_u16(wire, static_cast<uint16_t>(label.size()));
                    wire.append(label);
                }
            }
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_sim_conversation_snapshots(std::span<const std::string_view> input,
    std::span<SimConversationSnapshot> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim conversation decode batch size mismatch";
        return false;
    }

    std::vector<SimConversationSnapshot> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i].size() < rncv_header_bytes || input[i].size() > sim_conversation_wire_bytes_limit) {
            error = "RNCV payload size out of range";
            return false;
        }
        Reader r{input[i]};
        char magic[4]{};
        uint16_t version = 0;
        uint8_t status = 0;
        uint8_t role = 0;
        uint8_t flags = 0;
        uint8_t pad0 = 0;
        uint16_t animation = 0;
        uint32_t delay = 0;
        uint64_t world = 0;
        uint64_t tick = 0;
        uint64_t conversation_id = 0;
        uint64_t listener_bits = 0;
        uint64_t speaker_bits = 0;
        uint32_t entry_node_index = UINT32_MAX;
        uint16_t reply_count = 0;
        uint16_t selected = 0;
        if (!r.read_bytes(magic, 4) || std::memcmp(magic, "RNCV", 4) != 0
            || !r.read_u16(version) || (version != 1 && version != sim_conversation_wire_version)
            || !r.read_u8(status) || !valid_conversation_status(status)
            || !r.read_u8(role) || !valid_conversation_role(role)
            || !r.read_u8(flags) || !r.read_u8(pad0) || pad0 != 0
            || !r.read_u16(animation)
            || !r.read_u32(delay)
            || !r.read_u64(world)
            || !r.read_u64(tick)
            || !r.read_u64(conversation_id)
            || !r.read_u64(listener_bits)
            || !r.read_u64(speaker_bits)
            || !r.read_u32(entry_node_index)
            || !r.read_u16(reply_count) || reply_count > sim_conversation_reply_limit
            || !r.read_u16(selected) || selected > sim_conversation_reply_limit
            || (selected != 0 && version == 1)) {
            error = "malformed RNCV header";
            return false;
        }

        auto& snap = staged[i];
        snap.world = world;
        snap.tick = tick;
        snap.conversation_id = conversation_id;
        snap.listener = ObjectHandle::from_ull(listener_bits);
        snap.speaker = ObjectHandle::from_ull(speaker_bits);
        snap.status = status;
        snap.role = role;
        snap.flags = flags;
        snap.entry_node_index = entry_node_index;
        if (selected) { snap.selected_reply = selected - 1; }
        snap.animation = animation;
        snap.delay = delay;

        uint32_t entry_text_len = 0;
        uint16_t speaker_tag_len = 0;
        uint16_t sound_len = 0;
        if (!r.read_u32(entry_text_len) || entry_text_len > sim_conversation_text_limit
            || !r.read_string(entry_text_len, snap.entry_text)
            || !r.read_u16(speaker_tag_len) || speaker_tag_len > sim_conversation_tag_limit
            || !r.read_string(speaker_tag_len, snap.speaker_tag)
            || !r.read_u16(sound_len) || sound_len > sim_conversation_tag_limit
            || !r.read_string(sound_len, snap.sound)) {
            error = "malformed RNCV body strings";
            return false;
        }

        snap.replies.resize(reply_count);
        for (uint16_t k = 0; k < reply_count; ++k) {
            auto& reply = snap.replies[k];
            uint32_t text_len = 0;
            uint16_t tag_len = 0;
            if (!r.read_u32(reply.reply_index)
                || !r.read_u32(text_len) || text_len > sim_conversation_text_limit
                || !r.read_string(text_len, reply.text)
                || !r.read_u16(tag_len) || tag_len > sim_conversation_tag_limit
                || !r.read_string(tag_len, reply.speaker_tag)) {
                error = "malformed RNCV reply row";
                return false;
            }
            if (version >= 2) {
                for (auto* label : {&reply.tag, &reply.check, &reply.locked_reason}) {
                    if (!r.read_u16(tag_len) || tag_len > sim_conversation_tag_limit || !r.read_string(tag_len, *label)) {
                        error = "malformed RNCV choice annotation";
                        return false;
                    }
                }
            }
        }

        if (r.pos != input[i].size()) {
            error = "RNCV trailing bytes";
            return false;
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool encode_sim_journal_snapshots(std::span<const SimJournalSnapshot> input,
    std::span<std::string> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim journal encode batch size mismatch";
        return false;
    }

    std::vector<std::string> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& snap = input[i];
        if (snap.entries.size() > sim_journal_entry_limit) {
            error = "sim journal snapshot entry count exceeds limit";
            return false;
        }

        const bool objectives = std::ranges::any_of(snap.entries, [](const auto& row) { return !row.objective.name.empty(); });
        size_t total_bytes = rnjv_header_bytes;
        for (const auto& entry : snap.entries) {
            if (entry.quest_tag.empty() || entry.quest_tag.size() > sim_journal_tag_limit) {
                error = "sim journal entry quest_tag empty or exceeds limit";
                return false;
            }
            if (!entry.objective.valid() || (!entry.objective.name.empty() && entry.completed != (entry.objective.outcome == gameplay::JournalOutcome::completed))) {
                error = "invalid RNJV objective";
                return false;
            }
            const size_t row_bytes = sizeof(uint16_t) + entry.quest_tag.size()
                + sizeof(uint32_t) + sizeof(uint32_t) + sizeof(uint8_t) + sizeof(uint8_t)
                + (objectives ? journal_objective_wire_bytes(entry.objective) : 0);
            if (row_bytes > sim_journal_wire_bytes_limit - total_bytes) {
                error = "sim journal snapshot exceeds wire byte limit";
                return false;
            }
            total_bytes += row_bytes;
        }

        auto& wire = staged[i];
        wire.reserve(total_bytes);
        wire.append("RNJV", 4);
        write_u16(wire, objectives ? sim_journal_wire_version : 1);
        write_u8(wire, snap.flags);
        write_u8(wire, 0);
        write_u64(wire, snap.world);
        write_u64(wire, snap.tick);
        write_u64(wire, snap.actor.to_ull());
        write_u32(wire, static_cast<uint32_t>(snap.entries.size()));

        for (const auto& entry : snap.entries) {
            write_u16(wire, static_cast<uint16_t>(entry.quest_tag.size()));
            wire.append(entry.quest_tag);
            write_u32(wire, entry.entry_id);
            write_u32(wire, entry.xp_awarded);
            write_u8(wire, entry.completed ? 1u : 0u);
            write_u8(wire, 0);
            if (objectives) { append_journal_objective(wire, entry.objective); }
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

bool decode_sim_journal_snapshots(std::span<const std::string_view> input,
    std::span<SimJournalSnapshot> output, std::string& error)
{
    error.clear();
    if (input.size() != output.size()) {
        error = "sim journal decode batch size mismatch";
        return false;
    }

    std::vector<SimJournalSnapshot> staged(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i].size() < rnjv_header_bytes || input[i].size() > sim_journal_wire_bytes_limit) {
            error = "RNJV payload size out of range";
            return false;
        }
        Reader r{input[i]};
        char magic[4]{};
        uint16_t version = 0;
        uint8_t flags = 0;
        uint8_t pad0 = 0;
        uint64_t world = 0;
        uint64_t tick = 0;
        uint64_t actor_bits = 0;
        uint32_t entry_count = 0;
        if (!r.read_bytes(magic, 4) || std::memcmp(magic, "RNJV", 4) != 0
            || !r.read_u16(version) || (version != 1 && version != sim_journal_wire_version)
            || !r.read_u8(flags) || !r.read_u8(pad0) || pad0 != 0
            || !r.read_u64(world)
            || !r.read_u64(tick)
            || !r.read_u64(actor_bits)
            || !r.read_u32(entry_count) || entry_count > sim_journal_entry_limit) {
            error = "malformed RNJV header";
            return false;
        }

        auto& snap = staged[i];
        snap.world = world;
        snap.tick = tick;
        snap.actor = ObjectHandle::from_ull(actor_bits);
        snap.flags = flags;
        snap.entries.resize(entry_count);

        for (uint32_t e = 0; e < entry_count; ++e) {
            auto& entry = snap.entries[e];
            uint16_t tag_len = 0;
            uint8_t completed = 0;
            uint8_t pad = 0;
            if (!r.read_u16(tag_len) || tag_len == 0 || tag_len > sim_journal_tag_limit
                || !r.read_string(tag_len, entry.quest_tag)
                || !r.read_u32(entry.entry_id)
                || !r.read_u32(entry.xp_awarded)
                || !r.read_u8(completed) || completed > 1u
                || !r.read_u8(pad) || pad != 0) {
                error = "malformed RNJV entry row";
                return false;
            }
            entry.completed = completed != 0u;
            if (version >= 2 && (!read_journal_objective(r.data, r.pos, entry.objective) || (!entry.objective.name.empty() && entry.completed != (entry.objective.outcome == gameplay::JournalOutcome::completed)))) {
                error = "malformed RNJV objective";
                return false;
            }
        }

        if (r.pos != input[i].size()) {
            error = "RNJV trailing bytes";
            return false;
        }
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

} // namespace nw::server

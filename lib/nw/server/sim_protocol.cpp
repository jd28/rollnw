#include "sim_protocol.hpp"

#include <bit>
#include <cmath>
#include <cstring>

namespace nw::server {
namespace {

constexpr size_t rnsc_header_bytes = 20;
constexpr size_t rnsc_row_bytes = 52;

constexpr size_t rnsp_header_bytes = 40;
constexpr size_t rnsp_row_bytes = 44;

constexpr size_t rnse_header_bytes = 36;
constexpr size_t rnse_row_bytes = 44;

bool finite_vec3(glm::vec3 v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool valid_command_kind(uint8_t raw) noexcept
{
    return raw >= static_cast<uint8_t>(SimCommandKind::move_axis)
        && raw <= static_cast<uint8_t>(SimCommandKind::interact_placeable);
}

bool valid_event_kind(uint8_t raw) noexcept
{
    return raw >= static_cast<uint8_t>(SimEventKind::command_rejected)
        && raw <= static_cast<uint8_t>(SimEventKind::resync_required);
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
};

} // namespace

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
            write_f32(wire, cmd.point.x);
            write_f32(wire, cmd.point.y);
            write_f32(wire, cmd.point.z);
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
            uint8_t kind = 0;
            uint8_t cflags = 0;
            uint16_t reserved = 0;
            if (!r.read_u64(cmd.sequence)
                || !r.read_u64(actor_bits)
                || !r.read_u64(target_bits)
                || !r.read_f32(cmd.point.x)
                || !r.read_f32(cmd.point.y)
                || !r.read_f32(cmd.point.z)
                || !r.read_i32(cmd.param0)
                || !r.read_i32(cmd.param1)
                || !r.read_i32(cmd.param2)
                || !r.read_u8(kind)
                || !r.read_u8(cflags)
                || !r.read_u16(reserved)
                || reserved != 0
                || !valid_command_kind(kind)
                || !finite_vec3(cmd.point)) {
                error = "malformed RNSC command row";
                return false;
            }
            cmd.actor = ObjectHandle::from_ull(actor_bits);
            cmd.target = ObjectHandle::from_ull(target_bits);
            cmd.kind = static_cast<SimCommandKind>(kind);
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

        auto& wire = staged[i];
        wire.reserve(rnsp_header_bytes + frame.actors.size() * rnsp_row_bytes
            + frame.removed.size() * sizeof(uint64_t));
        wire.append("RNSP", 4);
        write_u16(wire, sim_pose_wire_version);
        write_u8(wire, frame.flags);
        write_u8(wire, 0);
        write_u64(wire, frame.world);
        write_u64(wire, frame.tick);
        write_u64(wire, frame.area.to_ull());
        write_u32(wire, static_cast<uint32_t>(frame.actors.size()));
        write_u32(wire, static_cast<uint32_t>(frame.removed.size()));

        for (const auto& row : frame.actors) {
            if (!finite_vec3(row.position) || !std::isfinite(row.yaw) || !std::isfinite(row.speed)) {
                error = "sim pose row has non-finite transform";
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
            write_u16(wire, 0);
            write_i32(wire, row.hp_current);
            write_i32(wire, row.hp_max);
        }

        for (const auto h : frame.removed) {
            write_u64(wire, h.to_ull());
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
            || !r.read_u16(version) || version != sim_pose_wire_version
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
            + static_cast<size_t>(actor_count) * rnsp_row_bytes
            + static_cast<size_t>(removed_count) * sizeof(uint64_t);
        if (input[i].size() != expected_size) {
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
            uint16_t reserved = 0;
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
                || !r.read_u16(reserved)
                || reserved != 0
                || !r.read_i32(row.hp_current)
                || !r.read_i32(row.hp_max)
                || !finite_vec3(row.position)
                || !std::isfinite(row.yaw)
                || !std::isfinite(row.speed)) {
                error = "malformed RNSP actor row";
                return false;
            }
            row.actor = ObjectHandle::from_ull(actor_bits);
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
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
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
        write_u16(wire, sim_event_wire_version);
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
            || !r.read_u16(version) || version != sim_event_wire_version
            || !r.read_u8(flags) || !r.read_u8(pad) || pad != 0
            || !r.read_u64(world)
            || !r.read_u64(tick)
            || !r.read_u64(area_bits)
            || !r.read_u32(event_count) || event_count == 0 || event_count > sim_event_batch_limit) {
            error = "malformed RNSE header";
            return false;
        }
        const size_t expected_size = rnse_header_bytes + static_cast<size_t>(event_count) * rnse_row_bytes;
        if (input[i].size() != expected_size) {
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
    }

    for (size_t i = 0; i < staged.size(); ++i) {
        output[i] = std::move(staged[i]);
    }
    return true;
}

} // namespace nw::server

#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace nw::toolset {

// The child replaces a short counts file independently of ready.json.
// Only forward progress may extend startup. A stale file cannot mask a stall.
struct NavigationProgress {
    uint64_t next_poll = 0;
    uint32_t completed = 0;
    uint32_t total = 0;
    std::string message;

    bool poll(const std::filesystem::path& file, uint64_t now)
    {
        if (now < next_poll || (total && completed == total)) { return false; }
        next_poll = now + 200;
        std::ifstream stream(file, std::ios::binary | std::ios::ate);
        if (!stream || stream.tellg() > 64) { return false; }
        stream.seekg(0);
        int64_t done, count, baked;
        if (!(stream >> done >> count >> baked) || done < 0 || count <= 0 || count > UINT32_MAX
            || done > count || baked < 0 || baked > done
            || (total && (count != total || done <= completed))) { return false; }
        stream >> std::ws;
        if (!stream.eof()) { return false; }
        completed = static_cast<uint32_t>(done);
        total = static_cast<uint32_t>(count);
        message = completed == total
            ? "Navigation ready."
            : "Preparing navigation… " + std::to_string(completed) + " / " + std::to_string(total)
                + " areas checked, " + std::to_string(baked) + " baked.";
        return true;
    }
};

} // namespace nw::toolset

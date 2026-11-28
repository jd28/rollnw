#include "ByteArray.hpp"

#include "../log.hpp"
#include "../util/templates.hpp"
#include "base64.hpp"
#include "error_context.hpp"
#include "platform.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>

namespace fs = std::filesystem;

namespace nw {

ByteArray::ByteArray(const uint8_t* buffer, size_t len)
{
    append(buffer, len);
}

void ByteArray::append(const void* buffer, size_t len)
{
    auto b = reinterpret_cast<const uint8_t*>(buffer);
    reserve(size() + len);
    for (size_t i = 0; i < len; ++i) {
        push_back(b[i]);
    }
}

bool ByteArray::read_at(size_t offset, void* buffer, size_t sz) const
{
    if (offset > size() || sz > size() - offset) {
        return false;
    }
    if (sz == 0) { return true; }
    memcpy(buffer, data() + offset, sz);
    return true;
}

StringView ByteArray::string_view() const
{
    return {reinterpret_cast<const char*>(data()), size()};
}

bool ByteArray::write_to(const std::filesystem::path& path) const
{
    if (size() == 0) { return false; }
    std::ofstream out{path, std::ios_base::binary};
    if (!out.is_open()) { return false; }
    return !!ostream_write(out, data(), size());
}

ByteArray ByteArray::from_file(const std::filesystem::path& path, size_t max_bytes)
{
    ByteArray ba;
    const auto name = path_to_string(path);
    ERRARE("[resources/file] path='{}' limit={}", std::string_view{name}, max_bytes);

    if (fs::exists(path)) {
        std::ifstream f{path, std::ios_base::binary};
        if (!f.is_open()) {
            LOG_F(ERROR, "Unable to open file '{}'", path);
            return ba;
        }
        const bool bounded = max_bytes != SIZE_MAX;
        const auto modified = bounded ? fs::last_write_time(path) : fs::file_time_type{};
        auto size = fs::file_size(path);
        ERRARE("[resources/file] bytes={} limit={}", size, max_bytes);
        require_with_context(size <= max_bytes, "Resource file exceeds byte budget");
        ba.resize(size);
        if (!istream_read(f, ba.data(), size)) {
            LOG_F(ERROR, "Failed to read file '{}'", path);
            ba.clear();
        }
        require_with_context(!bounded || (fs::file_size(path) == size && fs::last_write_time(path) == modified), "Resource file changed during bounded read");
    } else {
        LOG_F(ERROR, "File '{}' does not exist", path);
    }

    return ba;
}

void from_json(const nlohmann::json& json, ByteArray& ba)
{
    if (json.is_string()) {
        ba = from_base64(json.get<String>());
    }
}

void to_json(nlohmann::json& json, const ByteArray& ba)
{
    json = to_base64(ba.span());
}

} // namespace nw

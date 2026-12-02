#include "workspace_files.hpp"

#include "../util/error_context.hpp"
#include "../util/platform.hpp"
#include "../util/utf8.hpp"
#include "browser_protocol.hpp"
#include "catalog_views.hpp"
#include "crypto_primitives.hpp"
#include "workspace_store.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <ostream>
#include <span>
#include <stdexcept>
#include <streambuf>
#include <system_error>

#ifdef _WIN32
#define NOMINMAX
#include <nowide/convert.hpp>
#include <windows.h>
#else
#include <cstdlib>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nw::server::detail {
namespace {
namespace fs = std::filesystem;

// The standard JSON stream adapter reuses the native serializer while this
// sink bounds indentation/escaping expansion before appending any bytes.
class WorkspaceJsonBuffer : public std::streambuf {
public:
    explicit WorkspaceJsonBuffer(size_t limit, bool retain = true, uint32_t depth = 0)
        : limit_{limit}
        , retain_{retain}
        , depth_shift_{size_t{depth} * 4}
    {
    }

    std::string bytes;
    size_t size() const noexcept { return used_; }

private:
    std::streamsize xsputn(const char* data, std::streamsize count) override
    {
        require_with_context(count >= 0 && static_cast<uint64_t>(count) <= limit_ - used_,
            "Workspace JSON exceeds byte limit");
        const auto amount = static_cast<size_t>(count);
        size_t shifted = 0;
        if (depth_shift_ && amount) {
            // Strings/keys escape line breaks; every actual emitted newline is
            // followed by indentation that gains four spaces per outer depth.
            const auto newlines = static_cast<size_t>(std::count(data, data + amount, '\n'));
            require_with_context(newlines <= (limit_ - used_ - amount) / depth_shift_,
                "Workspace JSON indentation exceeds byte limit");
            shifted = newlines * depth_shift_;
        }
        used_ += amount + shifted;
        if (retain_) { bytes.append(data, amount); }
        return count;
    }

    int_type overflow(int_type character) override
    {
        if (traits_type::eq_int_type(character, traits_type::eof())) { return traits_type::not_eof(character); }
        const auto byte = traits_type::to_char_type(character);
        xsputn(&byte, 1);
        return character;
    }

    size_t limit_;
    bool retain_;
    size_t depth_shift_, used_ = 0;
};

[[noreturn]] void json_measurement_failure(std::string_view message, uint32_t depth, size_t events)
{
    ERRARE("[server/files] measure JSON depth={} events={}", depth, events);
    throw std::runtime_error(error_with_context(message));
}

void count_json_events(const nlohmann::json& value, uint32_t depth, size_t& events)
{
    if (depth > catalog_area_json_depth_limit) {
        json_measurement_failure("Workspace JSON exceeds depth limit", depth, events);
    }
    if (value.is_binary() || value.is_discarded() || (value.is_number_float() && !std::isfinite(value.get<double>()))) {
        json_measurement_failure("Workspace JSON contains an unsupported/nonfinite value", depth, events);
    }
    const auto own = value.is_primitive() ? size_t{1} : size_t{2};
    if (own > catalog_area_json_events_limit - events) {
        json_measurement_failure("Workspace JSON exceeds event limit", depth, events);
    }
    events += own;
    if (value.is_primitive()) { return; }
    for (const auto& child : value) {
        if (value.is_object()) {
            if (events == catalog_area_json_events_limit) {
                json_measurement_failure("Workspace JSON exceeds event limit", depth + 1, events);
            }
            ++events;
        }
        count_json_events(child, depth + 1, events);
    }
}

[[noreturn]] void os_error(const char* action)
{
#ifdef _WIN32
    const auto code = static_cast<int>(GetLastError());
    throw std::system_error(code, std::system_category(), error_with_context(action));
#else
    const auto code = errno;
    throw std::system_error(code, std::generic_category(), error_with_context(action));
#endif
}

std::string hex(const unsigned char* data, size_t size)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string out(size * 2, '0');
    for (size_t i = 0; i < size; ++i) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 15];
    }
    return out;
}

#ifdef _WIN32
fs::path win32_io_path(const fs::path& path)
{
    auto normalized = fs::absolute(path).lexically_normal();
    normalized.make_preferred();
    const auto& native = normalized.native();
    if (native.size() < 240 || native.starts_with(L"\\\\?\\")) { return normalized; }
    if (native.starts_with(L"\\\\")) { return fs::path{L"\\\\?\\UNC\\" + native.substr(2)}; }
    return fs::path{L"\\\\?\\" + native};
}
#else
const fs::path& win32_io_path(const fs::path& path) noexcept
{
    return path;
}
#endif

void ensure_directories(const fs::path& directory)
{
    const auto context_path = path_to_string(directory);
    ERRARE("[server/files] ensure_directories path='{}'", std::string_view{context_path});
    try {
        if (directory.empty()) { return; }
        const auto io_dir = win32_io_path(directory);
        const auto status = fs::symlink_status(io_dir);
        if (fs::is_symlink(status)) { throw std::runtime_error(error_with_context("Workspace directory is a symlink")); }
        if (fs::is_directory(status)) { return; }
        if (fs::exists(status)) { throw std::runtime_error(error_with_context("Workspace directory is not a directory")); }
        ensure_directories(directory.parent_path());
        fs::create_directory(io_dir);
        sync_workspace_directory(directory.parent_path());
    } catch (const fs::filesystem_error& ex) {
        throw fs::filesystem_error(error_with_context(ex.what()), ex.path1(), ex.path2(), ex.code());
    }
}
} // namespace

std::string encode_workspace_json(const nlohmann::json& document, size_t limit)
{
    ERRARE("[server/files] encode JSON limit={}", limit);
    WorkspaceJsonBuffer buffer{limit};
    std::ostream stream{&buffer};
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream << std::setw(4) << document;
    return std::move(buffer.bytes);
}

bool measure_workspace_json(std::span<const WorkspaceJsonMeasure> input,
    std::span<WorkspaceJsonMetrics> output, std::string& error, size_t byte_limit)
{
    ERRARE("[server/files] measure JSON input={} output={} byte_limit={}", input.size(), output.size(), byte_limit);
    error.clear();
    try {
        constexpr size_t batch_limit = 128;
        require_with_context(input.size() == output.size() && input.size() <= batch_limit,
            "Invalid workspace JSON measurement batch");
        require_with_context(byte_limit <= size_t{2} * 1024 * 1024 * 1024 && (byte_limit || input.empty()),
            "Invalid workspace JSON measurement byte allowance");
        std::array<WorkspaceJsonMetrics, batch_limit> staged{};
        size_t bytes = 0, events = 0;
        for (size_t i = 0; i < input.size(); ++i) {
            const auto& row = input[i];
            ERRARE("[server/files] measure JSON row={} depth={}", i, row.depth);
            try {
                require_with_context(row.value != nullptr, "Null workspace JSON measurement subtree");
                const auto previous_events = events;
                count_json_events(*row.value, row.depth, events);
                WorkspaceJsonBuffer counter{byte_limit - bytes, false, row.depth};
                std::ostream stream{&counter};
                stream.exceptions(std::ios::badbit | std::ios::failbit);
                stream << std::setw(4) << *row.value;
                staged[i] = {counter.size(), events - previous_events};
                bytes += counter.size();
            } catch (const std::exception& ex) {
                // Capture row/depth before JSON's UTF-8 exception unwinds them.
                throw std::runtime_error(error_with_context(ex.what()));
            }
        }
        std::ranges::copy(std::span{staged}.first(input.size()), output.begin());
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

std::string workspace_digest(std::string_view bytes)
{
    ERRARE("[server/files] hash bytes={}", bytes.size());
    return sha256_hex(bytes);
}

std::string workspace_random_token()
{
    std::array<uint8_t, 32> bytes{};
    if (!fill_random_bytes(bytes)) { throw std::runtime_error(error_with_context("Cannot generate workspace token")); }
    return hex(bytes.data(), bytes.size());
}

std::string workspace_path_key(std::string_view path)
{
    ERRARE("[server/files] validate resource path='{}' bytes={}", path, path.size());
    if (!valid_catalog_path(path)) { throw std::runtime_error(error_with_context("Invalid workspace resource path")); }
    require_with_context(string::valid_utf8(path), "Workspace resource path is not valid UTF-8");
    std::string key{path};
    for (auto& c : key) {
        if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c + ('a' - 'A')); }
    }
    std::string_view remaining{key};
    while (!remaining.empty()) {
        const auto slash = remaining.find('/');
        const auto part = remaining.substr(0, slash);
        const auto stem = part.substr(0, part.find('.'));
        ERRARE("[server/files] component='{}'", part);
        if (part == ".rollnw" || part == ".git" || part.find_first_of("<>\"|?*") != part.npos
            || stem == "con" || stem == "prn" || stem == "aux" || stem == "nul"
            || (stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) && stem[3] >= '1' && stem[3] <= '9')) {
            throw std::runtime_error(error_with_context("Reserved workspace path component"));
        }
        if (slash == remaining.npos) { break; }
        remaining.remove_prefix(slash + 1);
    }
    return key;
}

fs::path workspace_path(const fs::path& root, std::string_view path)
{
    const auto context_root = path_to_string(root);
    ERRARE("[server/files] resolve root='{}' resource='{}'", std::string_view{context_root}, path);
    try {
        (void)workspace_path_key(path);
        auto result = root;
#ifdef _WIN32
        const fs::path native{nowide::widen(std::string{path})};
#else
        const fs::path native{path};
#endif
        for (const auto& part : native) {
            result /= part;
            const auto io_result = win32_io_path(result);
            const auto status = fs::symlink_status(io_result);
            if (fs::is_symlink(status)) { throw std::runtime_error(error_with_context("Workspace path contains a symlink")); }
            if (fs::is_regular_file(status) && fs::hard_link_count(io_result) != 1) {
                throw std::runtime_error(error_with_context("Workspace file has hard-link aliases"));
            }
        }
        return result;
    } catch (const fs::filesystem_error& ex) {
        throw fs::filesystem_error(error_with_context(ex.what()), ex.path1(), ex.path2(), ex.code());
    }
}

std::string read_workspace_file(const fs::path& path, uint64_t limit)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/files] read_workspace_file path='{}'", std::string_view{context_path});
    try {
        const auto io_path = win32_io_path(path);
        if (!fs::is_regular_file(fs::symlink_status(io_path)) || fs::hard_link_count(io_path) != 1) {
            throw std::runtime_error(error_with_context("Workspace input is not an unaliased regular file: " + path_to_string(path)));
        }
        const auto size = fs::file_size(io_path);
        const auto modified = fs::last_write_time(io_path);
        ERRARE("[server/files] actual_bytes={} limit={}", size, limit);
        if (size > limit || size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
            throw std::runtime_error(error_with_context("Workspace file exceeds byte limit"));
        }
        std::ifstream input{io_path, std::ios::binary};
        std::string bytes(static_cast<size_t>(size), '\0');
        if (!input || !input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))
            || input.peek() != std::char_traits<char>::eof() || input.bad()
            || fs::file_size(io_path) != size || fs::last_write_time(io_path) != modified) {
            throw std::runtime_error(error_with_context("Cannot read stable workspace bytes: " + path_to_string(path)));
        }
        return bytes;
    } catch (const fs::filesystem_error& ex) {
        throw fs::filesystem_error(error_with_context(ex.what()), ex.path1(), ex.path2(), ex.code());
    }
}

void sync_workspace_directory(const fs::path& directory)
{
    const auto context_path = path_to_string(directory);
    ERRARE("[server/files] sync directory path='{}'", std::string_view{context_path});
#ifdef _WIN32
    // Win32 does not expose POSIX directory fsync. File buffers and publication
    // use FlushFileBuffers / MOVEFILE_WRITE_THROUGH below. Windows power-loss
    // durability is explicitly an unverified platform gate in the plan.
    (void)directory;
#else
    const auto path = directory.empty() ? fs::path{"."} : directory;
    const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { os_error("open workspace directory"); }
    const int result = ::fsync(fd);
    const int saved_errno = errno;
    ::close(fd);
    if (result != 0) {
        errno = saved_errno;
        os_error("sync workspace directory");
    }
#endif
}

void write_workspace_file(const fs::path& path, std::string_view bytes)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/files] write_workspace_file path='{}'", std::string_view{context_path});
    ERRARE("[server/files] write bytes={}", bytes.size());
    ensure_directories(path.parent_path());
#ifdef _WIN32
    const auto io_path = win32_io_path(path);
    const auto handle = CreateFileW(io_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) { os_error("create workspace file"); }
    try {
        while (!bytes.empty()) {
            const auto count = static_cast<DWORD>(std::min<size_t>(bytes.size(), 1024 * 1024));
            DWORD written = 0;
            if (!WriteFile(handle, bytes.data(), count, &written, nullptr) || written == 0) { os_error("write workspace file"); }
            bytes.remove_prefix(written);
        }
        if (!FlushFileBuffers(handle)) { os_error("sync workspace file"); }
    } catch (...) {
        CloseHandle(handle);
        throw;
    }
    if (!CloseHandle(handle)) { os_error("close workspace file"); }
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { os_error("create workspace file"); }
    try {
        while (!bytes.empty()) {
            const auto written = ::write(fd, bytes.data(), bytes.size());
            if (written < 0 && errno == EINTR) { continue; }
            if (written <= 0) { os_error("write workspace file"); }
            bytes.remove_prefix(static_cast<size_t>(written));
        }
        if (::fsync(fd) != 0) { os_error("sync workspace file"); }
    } catch (...) {
        ::close(fd);
        throw;
    }
    if (::close(fd) != 0) { os_error("close workspace file"); }
#endif
    sync_workspace_directory(path.parent_path());
}

void create_workspace_directories(const fs::path& directory)
{
    const auto context_path = path_to_string(directory);
    ERRARE("[server/files] create_workspace_directories path='{}'", std::string_view{context_path});
    ensure_directories(directory);
}

void publish_workspace_file(const fs::path& temporary, const fs::path& destination)
{
    const auto context_from = path_to_string(temporary), context_to = path_to_string(destination);
    ERRARE("[server/files] publish temporary='{}' destination='{}'", std::string_view{context_from}, std::string_view{context_to});
#ifdef _WIN32
    const auto io_from = win32_io_path(temporary), io_to = win32_io_path(destination);
    if (!MoveFileExW(io_from.c_str(), io_to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        os_error("publish workspace file");
    }
#else
    if (::rename(temporary.c_str(), destination.c_str()) != 0) { os_error("publish workspace file"); }
#endif
    sync_workspace_directory(destination.parent_path());
    if (temporary.parent_path() != destination.parent_path()) { sync_workspace_directory(temporary.parent_path()); }
}

void sync_workspace_file(const fs::path& path)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/files] sync_workspace_file path='{}'", std::string_view{context_path});
#ifdef _WIN32
    const auto io_path = win32_io_path(path);
    const auto handle = CreateFileW(io_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) { os_error("open workspace sync file"); }
    const bool flushed = FlushFileBuffers(handle);
    const auto saved_error = GetLastError();
    CloseHandle(handle);
    if (!flushed) {
        SetLastError(saved_error);
        os_error("sync workspace file");
    }
#else
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) { os_error("open workspace sync file"); }
    const int result = ::fsync(fd);
    const int saved_errno = errno;
    ::close(fd);
    if (result != 0) {
        errno = saved_errno;
        os_error("sync workspace file");
    }
#endif
}

void remove_workspace_file(const fs::path& path)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/files] remove_workspace_file path='{}'", std::string_view{context_path});
    try {
        if (!fs::remove(win32_io_path(path))) { throw std::runtime_error(error_with_context("Cannot remove workspace temporary file")); }
        sync_workspace_directory(path.parent_path());
    } catch (const fs::filesystem_error& ex) {
        throw fs::filesystem_error(error_with_context(ex.what()), ex.path1(), ex.path2(), ex.code());
    }
}

WorkspaceLock::~WorkspaceLock()
{
    if (handle_ == -1) { return; }
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    ::close(static_cast<int>(handle_));
#endif
}

void WorkspaceLock::acquire(const fs::path& path)
{
    const auto context_path = path_to_string(path);
    ERRARE("[server/files] WorkspaceLock::acquire path='{}'", std::string_view{context_path});
    if (handle_ != -1) { throw std::runtime_error(error_with_context("Workspace lock already held")); }
#ifdef _WIN32
    const auto io_path = win32_io_path(path);
    const auto handle = CreateFileW(io_path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) { os_error("open workspace lock"); }
    BY_HANDLE_FILE_INFORMATION info{};
    OVERLAPPED overlapped{};
    if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1
        || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        || !LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped)) {
        CloseHandle(handle);
        throw std::runtime_error(error_with_context("Workspace is owned by another process or lock is invalid"));
    }
    handle_ = reinterpret_cast<intptr_t>(handle);
#else
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { os_error("open workspace lock"); }
    struct stat info{};
    if (::fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_nlink != 1 || ::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        throw std::runtime_error(error_with_context("Workspace is owned by another process or lock is invalid"));
    }
    handle_ = fd;
#endif
}

} // namespace nw::server::detail

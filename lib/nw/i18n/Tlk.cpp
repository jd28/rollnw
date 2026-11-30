#include "Tlk.hpp"

#include "../i18n/Language.hpp"
#include "../i18n/conversion.hpp"
#include "../log.hpp"
#include "../util/macros.hpp"
#include "../util/platform.hpp"
#include "../util/templates.hpp"

#include <fstream>
#include <limits>
#include <utility>

namespace fs = std::filesystem;

namespace nw {

Tlk::Tlk(LanguageID language)
{
    reset(language);
}

Tlk::Tlk(std::filesystem::path filename)
    : path_{std::move(filename)}
{
    load();
}

Tlk::Tlk(Tlk&& other)
    : path_{std::move(other.path_)}
    , bytes_{std::move(other.bytes_)}
    , header_{other.header_}
    , modified_strings_{std::move(other.modified_strings_)}
    , loaded_{other.loaded_}
{
    refresh_elements();
    other.header_ = {};
    other.elements_ = nullptr;
    other.loaded_ = false;
}

Tlk& Tlk::operator=(Tlk&& other)
{
    if (this == &other) { return *this; }

    path_ = std::move(other.path_);
    bytes_ = std::move(other.bytes_);
    header_ = other.header_;
    modified_strings_ = std::move(other.modified_strings_);
    loaded_ = other.loaded_;
    refresh_elements();

    other.header_ = {};
    other.elements_ = nullptr;
    other.loaded_ = false;
    return *this;
}

String Tlk::get(uint32_t strref) const
{
    String result;
    if (!loaded_) {
        LOG_F(ERROR, "attempting to get string from invalid tlk");
        return result;
    }

    if (strref == 0xFFFFFFFF) { return result; }

    auto it = modified_strings_.find(strref);
    if (it != std::end(modified_strings_)) {
        return it->second;
    }

    if (strref >= header_.str_count || !elements_) {
        VLOG_F(1, "attempting to get string from invalid strref: {}", strref);
        return result;
    }

    const auto& ele = elements_[strref];
    if (header_.str_offset <= bytes_.size()
        && ele.offset <= bytes_.size() - header_.str_offset
        && ele.size <= bytes_.size() - header_.str_offset - ele.offset) {
        const char* temp = reinterpret_cast<const char*>(bytes_.data() + header_.str_offset + ele.offset);
        String s = string::sanitize_colors({temp, ele.size});
        result = to_utf8_by_langid(s, language_id());
    } else {
        LOG_F(ERROR, "failed to read strref: {}", strref);
    }

    return result;
}

LanguageID Tlk::language_id() const noexcept
{
    return static_cast<LanguageID>(header_.language_id);
}

bool Tlk::modified() const noexcept
{
    return modified_strings_.size() > 0;
}

void Tlk::reset(LanguageID language)
{
    path_.clear();
    bytes_.clear();
    header_ = {};
    header_.language_id = static_cast<uint32_t>(language);
    elements_ = nullptr;
    modified_strings_.clear();
    loaded_ = true;
}

void Tlk::load_from(std::filesystem::path filename)
{
    path_ = std::move(filename);
    bytes_.clear();
    header_ = {};
    elements_ = nullptr;
    modified_strings_.clear();
    loaded_ = false;
    load();
}

void Tlk::set(uint32_t strref, StringView string)
{
    modified_strings_[strref] = String(string);
}

size_t Tlk::size() const noexcept
{
    return header_.str_count;
}

bool Tlk::valid() const noexcept
{
    return loaded_;
}

void Tlk::refresh_elements() noexcept
{
    if (!loaded_ || header_.str_count == 0) {
        elements_ = nullptr;
        return;
    }

    const size_t table_size = sizeof(TlkHeader) + sizeof(TlkElement) * static_cast<size_t>(header_.str_count);
    elements_ = bytes_.size() >= table_size
        ? reinterpret_cast<TlkElement*>(bytes_.data() + sizeof(TlkHeader))
        : nullptr;
}

void Tlk::save()
{
    save_as(path_);
}

void Tlk::save_as(const std::filesystem::path& path)
{
    // `str_count` is a count; `modified_strings_` keys are indices. Taking the
    // max of the two as if they were the same kind of number dropped the
    // highest strref ever written: setting strref N when str_count was <= N
    // produced a table of N entries, which does not include index N.
    uint32_t entry_count = header_.str_count;
    for (const auto& [k, v] : modified_strings_) {
        if (k == std::numeric_limits<uint32_t>::max()) { continue; }
        entry_count = std::max(entry_count, k + 1);
    }
    const uint32_t max_strref = entry_count;

    Vector<TlkElement> ele;
    ele.resize(entry_count);

    // The number of entries the loaded table actually has, captured before
    // header_.str_count is reassigned below. Both loops fall back to reading
    // elements_[i] for entries that were not modified, and that is only valid
    // for indices this table already had: a default-constructed Tlk has no
    // element array at all, and an appended strref pushes the new count past
    // the end of the old one.
    const uint32_t loaded_count = elements_ ? header_.str_count : 0;

    uint32_t orig_str_offset = header_.str_offset;
    header_.str_offset = static_cast<uint32_t>(sizeof(TlkHeader) + (ele.size() * sizeof(TlkElement)));
    uint32_t offset = 0;
    String tmp;
    ByteArray strings;

    for (uint32_t i = 0; i < max_strref; ++i) {
        auto it = modified_strings_.find(i);
        if (it != std::end(modified_strings_)) {
            ele[i].flags = TlkFlags::text;
            ele[i].offset = offset;
            tmp = from_utf8_by_langid(it->second, language_id());
            ele[i].size = static_cast<uint32_t>(tmp.size());
            offset += ele[i].size;
        } else if (i < loaded_count) {
            if (TlkFlags::text & elements_[i].flags) {
                ele[i].flags |= TlkFlags::text;
                ele[i].offset = offset;
                ele[i].size = elements_[i].size;
                offset += ele[i].size;
            }
            if (TlkFlags::sound & elements_[i].flags) {
                ele[i].flags |= TlkFlags::sound;
                ele[i].sound = elements_[i].sound;
            }
            if (TlkFlags::sound_length & elements_[i].flags) {
                ele[i].flags |= TlkFlags::sound_length;
                ele[i].snd_duration = elements_[i].snd_duration;
            }
        }
    }

    fs::path temp_path = fs::temp_directory_path() / path.filename();
    std::ofstream f{temp_path, std::ios::binary};

    header_.str_count = max_strref;
    ostream_write(f, &header_, sizeof(TlkHeader));
    ostream_write(f, ele.data(), ele.size() * sizeof(TlkElement));

    for (uint32_t i = 0; i < max_strref; ++i) {
        auto it = modified_strings_.find(i);
        if (it != std::end(modified_strings_)) {
            // Write the codepage-converted string, not the UTF-8 original.
            // The element's size was computed from the converted length above,
            // so writing the original truncated every non-ASCII string and
            // shifted the offset of every string after it.
            tmp = from_utf8_by_langid(it->second, language_id());
            ostream_write(f, tmp.data(), tmp.size());
        } else if (i < loaded_count) {
            if (TlkFlags::text & elements_[i].flags) {
                ostream_write(f, bytes_.data() + orig_str_offset + elements_[i].offset, elements_[i].size);
            }
        }
    }

    f.close();
    if (move_file_safely(temp_path, path)) {
        path_ = path;
        load(); // Maybe reloading isn't necessary..
    }
}

void Tlk::load()
{
    loaded_ = false;
    elements_ = nullptr;
    bytes_ = ByteArray::from_file(path_);
    if (modified_strings_.size()) {
        modified_strings_.clear();
    }

#define CHECK_OFF(value, msg)                                                                                     \
    do {                                                                                                          \
        if (!(value)) {                                                                                           \
            LOG_F(ERROR, "corrupt tlk: {}, error: {} ({})", path_, msg, ROLLNW_STRINGIFY(value));                 \
            bytes_.clear();                                                                                       \
            header_ = {};                                                                                         \
            elements_ = nullptr;                                                                                  \
            loaded_ = false;                                                                                      \
            return;                                                                                               \
        }                                                                                                         \
    } while (0)

    CHECK_OFF(bytes_.size() >= sizeof(TlkHeader), "invalid header");
    memcpy(&header_, bytes_.data(), sizeof(TlkHeader));
    CHECK_OFF(strncmp(header_.type.data(), "TLK ", 4) == 0, "invalid format type");
    CHECK_OFF(strncmp(header_.version.data(), "V3.0", 4) == 0, "invalid format version");
    CHECK_OFF(static_cast<size_t>(header_.str_count) <= (std::numeric_limits<size_t>::max() - sizeof(TlkHeader)) / sizeof(TlkElement),
        "strings corrupted");
    CHECK_OFF(bytes_.size() >= sizeof(TlkHeader) + sizeof(TlkElement) * header_.str_count,
        "strings corrupted");
    elements_ = header_.str_count == 0
        ? nullptr
        : reinterpret_cast<TlkElement*>(bytes_.data() + sizeof(TlkHeader));

    loaded_ = true;

#undef CHECK_OFF
}

} // namespace nw

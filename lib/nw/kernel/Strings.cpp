#include "Strings.hpp"

#include "../i18n/Language.hpp"
#include "../log.hpp"
#include "../util/error_context.hpp"
#include "../util/profile.hpp"
#include "../util/templates.hpp"
#include "../util/utf8.hpp"
#include "Config.hpp"
#include "Kernel.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <type_traits>
#include <utility>

namespace fs = std::filesystem;

namespace nw::kernel {

namespace {

void validate_text_variants(const LocString& text, std::string_view role)
{
    ERRARE("[kernel/strings] validating {} variants {}", role, text.size());
    bool first = true;
    uint32_t previous = 0;
    for (const auto& [id, value] : text) {
        ERRARE("[kernel/strings] locale {} bytes {}", id, value.size());
        const auto [language, feminine] = Language::to_base_id(id);
        require_with_context(!Language::to_string(language).empty()
                && Language::to_runtime_id(language, feminine) == id,
            "Unsupported text language or noncanonical locale ID");
        require_with_context(first || previous < id, "Text variants must have unique sorted locale IDs");
        require_with_context(value.size() <= 16 * 1024, "Text variant exceeds 16 KiB");
        require_with_context(value.find('\0') == String::npos && string::valid_utf8(value),
            "Text variant contains NUL or invalid UTF-8");
        first = false;
        previous = id;
    }
}

void charge_text_bytes(size_t amount, size_t& total)
{
    require_with_context(amount <= text_ref_batch_bytes_limit - total,
        "Prepared text references exceed 1 MiB");
    total += amount;
}

} // namespace

PreparedTextRefs::PreparedTextRefs(PreparedTextRefs&& other) noexcept
{
    *this = std::move(other);
}

PreparedTextRefs& PreparedTextRefs::operator=(PreparedTextRefs&& other) noexcept
{
    if (this == &other) { return *this; }
    strings_ = std::exchange(other.strings_, nullptr);
    generation_ = std::exchange(other.generation_, 0);
    original_size_ = std::exchange(other.original_size_, 0);
    original_authoring_count_ = std::exchange(other.original_authoring_count_, 0);
    original_authoring_bytes_ = std::exchange(other.original_authoring_bytes_, 0);
    bytes_ = std::exchange(other.bytes_, 0);
    count_ = std::exchange(other.count_, 0);
    ready_ = std::exchange(other.ready_, false);
    references_ = other.references_;
    entries_ = std::move(other.entries_);
    return *this;
}

const std::type_index Strings::type_index{typeid(Strings)};

Strings::Strings(MemoryResource* memory)
    : Service(memory)
    , string_pool_{8192, 128, allocator()}
{
}

String Strings::get(uint32_t strref, bool feminine) const
{
    if (strref == 0xFFFFFFFF) { return ""; }
    String result;
    if (Tlk::custom_flag & strref) {
        strref ^= Tlk::custom_flag;
        result = feminine ? customf_.get(strref) : custom_.get(strref);
    } else {
        result = feminine ? dialogf_.get(strref) : dialog_.get(strref);
    }
    return !result.empty() ? result : fmt::format("Bad Strref ({})", strref);
}

String Strings::get(const LocString& locstring, bool feminine) const
{
    if (locstring.contains(global_lang_, feminine)) {
        return locstring.get(global_lang_, feminine);
    } else {
        return get(locstring.strref(), feminine);
    }
}

String Strings::get(TextRef ref, bool feminine) const
{
    return get(ref, global_lang_, feminine);
}

String Strings::get_authored(const LocString& text, LanguageID language) const
{
    if (Language::to_string(language).empty()) { return {}; }
    const auto preferred = text.get(language);
    if (!preferred.empty()) { return preferred; }
    if (text.strref() != UINT32_MAX) {
        auto resolved = get(text.strref());
        if (!resolved.empty()) { return resolved; }
    }
    for (const auto& [id, value] : text) {
        (void)id;
        if (!value.empty()) { return value; }
    }
    return {};
}

String Strings::get_authored(TextRef ref, LanguageID language) const
{
    const auto* text = authored_text(ref);
    return text ? get_authored(*text, language) : String{};
}

String Strings::get(TextRef ref, LanguageID language, bool feminine) const
{
    if (language == LanguageID::invalid) { return ""; }

    const TextEntry* entry = get_text_entry(ref);
    if (!entry) { return ""; }

    if (entry->overrides.contains(language, feminine)) {
        return entry->overrides.get(language, feminine);
    }

    if (entry->text.contains(language, feminine)) {
        return entry->text.get(language, feminine);
    }

    return get(entry->text.strref(), feminine);
}

TextRef Strings::make_text_ref(uint32_t strref)
{
    text_entries_.push_back(TextEntry{LocString{strref}, LocString{}});
    return TextRef{static_cast<uint32_t>(text_entries_.size())};
}

TextRef Strings::make_text_ref(const LocString& locstring)
{
    TextEntry entry{locstring, LocString{}};
    text_entries_.push_back(std::move(entry));
    return TextRef{static_cast<uint32_t>(text_entries_.size())};
}

bool Strings::prepare_text_refs(std::span<const TextRefReplacement> replacements,
    PreparedTextRefs& prepared, std::string& error)
{
    ERRARE("[kernel/strings] preparing {} text reference replacements", replacements.size());
    try {
        require_with_context(services().get<Strings>() == this && services().generation() != 0,
            "Text references require the active Strings service");
        require_with_context(replacements.size() <= text_ref_batch_limit,
            "Text reference replacement count exceeds 128");
        const size_t max_size = std::min<size_t>(UINT32_MAX, text_entries_.max_size());
        require_with_context(text_entries_.size() <= max_size
                && replacements.size() <= max_size - text_entries_.size(),
            "Text reference catalogue has no index headroom");
        require_with_context(replacements.size() <= text_ref_authoring_count_limit - authoring_text_ref_count_,
            "Text reference authoring count quota exhausted");

        PreparedTextRefs staged;
        staged.strings_ = this;
        staged.generation_ = services().generation();
        staged.original_size_ = text_entries_.size();
        staged.original_authoring_count_ = authoring_text_ref_count_;
        staged.original_authoring_bytes_ = authoring_text_bytes_;
        staged.count_ = replacements.size();

        // Bound complete retained source content before copying. Copying may
        // reduce spare capacity; the staged copies are charged separately below.
        size_t source_bytes = replacements.size() * sizeof(TextEntry);
        for (size_t i = 0; i < replacements.size(); ++i) {
            const auto& replacement = replacements[i];
            ERRARE("[kernel/strings] replacement {} source {}", i, replacement.source.value);
            charge_text_bytes(replacement.authored.retained_bytes(), source_bytes);
            validate_text_variants(replacement.authored, "authored");
            if (replacement.source.valid()) {
                const auto* source = get_text_entry(replacement.source);
                require_with_context(source != nullptr, "Text replacement source does not resolve");
                charge_text_bytes(source->overrides.retained_bytes(), source_bytes);
                validate_text_variants(source->overrides, "override");
            }
        }

        staged.entries_.reserve(replacements.size());
        size_t staged_bytes = 0;
        require_with_context(staged.entries_.capacity() <= text_ref_batch_bytes_limit / sizeof(TextEntry),
            "Prepared text entry capacity exceeds 1 MiB");
        charge_text_bytes(staged.entries_.capacity() * sizeof(TextEntry), staged_bytes);
        staged.bytes_ = replacements.size() * sizeof(TextEntry);
        for (size_t i = 0; i < replacements.size(); ++i) {
            const auto& replacement = replacements[i];
            ERRARE("[kernel/strings] copying replacement {} source {}", i, replacement.source.value);
            const auto* source = get_text_entry(replacement.source);
            staged.entries_.push_back(TextEntry{replacement.authored, source ? source->overrides : LocString{}});
            const auto& entry = staged.entries_.back();
            const auto text_bytes = entry.text.retained_bytes();
            const auto override_bytes = entry.overrides.retained_bytes();
            charge_text_bytes(text_bytes, staged_bytes);
            charge_text_bytes(override_bytes, staged_bytes);
            staged.bytes_ += text_bytes + override_bytes;
            staged.references_[i] = TextRef{static_cast<uint32_t>(staged.original_size_ + i + 1)};
        }
        require_with_context(staged.bytes_ <= text_ref_authoring_bytes_limit - authoring_text_bytes_,
            "Text reference authoring byte quota exhausted");

        const size_t required = text_entries_.size() + replacements.size();
        if (required > text_entries_.capacity()) {
            const size_t capacity = text_entries_.capacity();
            const size_t growth = std::min(std::max(capacity, size_t{1}), max_size - capacity);
            text_entries_.reserve(std::max(required, capacity + growth));
        }
        staged.ready_ = true;
        prepared = std::move(staged);
        error.clear();
        return true;
    } catch (const std::exception& ex) {
        error = error_with_context(ex.what());
        return false;
    }
}

bool Strings::can_publish_text_refs(const PreparedTextRefs& prepared) const noexcept
{
    return prepared.ready_ && prepared.strings_ == this
        && services().get<Strings>() == this && prepared.generation_ == services().generation()
        && prepared.original_size_ == text_entries_.size()
        && prepared.original_authoring_count_ == authoring_text_ref_count_
        && prepared.original_authoring_bytes_ == authoring_text_bytes_
        && prepared.count_ <= text_entries_.capacity() - text_entries_.size()
        && prepared.count_ <= text_ref_authoring_count_limit - authoring_text_ref_count_
        && prepared.bytes_ <= text_ref_authoring_bytes_limit - authoring_text_bytes_;
}

void Strings::publish_text_refs_unchecked(PreparedTextRefs&& prepared) noexcept
{
    static_assert(std::is_nothrow_move_constructible_v<TextEntry>);
    prepared.ready_ = false;
    for (auto& entry : prepared.entries_) {
        text_entries_.push_back(std::move(entry));
    }
    authoring_text_ref_count_ += prepared.count_;
    authoring_text_bytes_ += prepared.bytes_;
}

bool Strings::publish_text_refs(PreparedTextRefs&& prepared) noexcept
{
    if (!can_publish_text_refs(prepared)) { return false; }
    publish_text_refs_unchecked(std::move(prepared));
    return true;
}

TextRef Strings::clone_text_ref(TextRef ref)
{
    const TextEntry* entry = get_text_entry(ref);
    if (!entry) { return {}; }

    text_entries_.push_back(*entry);
    return TextRef{static_cast<uint32_t>(text_entries_.size())};
}

bool Strings::set_text(TextRef ref, LanguageID language, StringView str, bool feminine)
{
    TextEntry* entry = get_text_entry(ref);
    if (!entry) { return false; }
    return entry->text.add(language, str, feminine);
}

bool Strings::set_text_override(TextRef ref, LanguageID language, StringView str, bool feminine)
{
    TextEntry* entry = get_text_entry(ref);
    if (!entry) { return false; }
    return entry->overrides.add(language, str, feminine);
}

void Strings::clear_text_override(TextRef ref, LanguageID language, bool feminine)
{
    TextEntry* entry = get_text_entry(ref);
    if (!entry) { return; }
    entry->overrides.remove(language, feminine);
}

const LocString* Strings::authored_text(TextRef ref) const
{
    const auto* entry = get_text_entry(ref);
    return entry ? &entry->text : nullptr;
}

LocString Strings::to_locstring(TextRef ref, bool include_overrides) const
{
    const TextEntry* entry = get_text_entry(ref);
    if (!entry) { return LocString{}; }

    LocString result = entry->text;
    if (include_overrides) {
        for (const auto& [lang, string] : entry->overrides) {
            auto base_lang = Language::to_base_id(lang);
            result.add(base_lang.first, string, base_lang.second);
        }
    }
    return result;
}

Strings::TextEntry* Strings::get_text_entry(TextRef ref)
{
    if (!ref.valid() || ref.value > text_entries_.size()) { return nullptr; }
    return &text_entries_[ref.value - 1];
}

const Strings::TextEntry* Strings::get_text_entry(TextRef ref) const
{
    if (!ref.valid() || ref.value > text_entries_.size()) { return nullptr; }
    return &text_entries_[ref.value - 1];
}

InternedString Strings::get_interned(StringView str) const
{
    auto it = interned_.find(str);
    if (it != std::end(interned_)) {
        return InternedString{&*it};
    }
    return {};
}

void Strings::initialize(ServiceInitTime time)
{
    NW_PROFILE_SCOPE_N("strings.initialize");

    if (time != ServiceInitTime::kernel_start && time != ServiceInitTime::module_pre_load) { return; }
    auto lang = Language::to_string(global_language());
    if (config().options().include_install && !config().install_path().empty()
        && config().version() == GameVersion::vEE) {
        auto path = config().install_path() / "lang" / lang / "data" / "dialog.tlk";
        auto tlk_path = path.string();
        NW_PROFILE_TEXT(tlk_path.data(), tlk_path.size());
        {
            NW_PROFILE_SCOPE_N("strings.initialize.load_dialog_tlk");
            load_dialog_tlk(path);
        }
    }
}

InternedString Strings::intern(StringView str)
{
    if (str.empty()) {
        LOG_F(ERROR, "strings: attempting to intern empty string");
        return {};
    }
    if (auto it = interned_.find(str); it != interned_.end()) {
        return InternedString(&*it);
    }
    return InternedString(&*interned_.emplace(str).first);
}

InternedString Strings::intern(uint32_t strref)
{
    return intern(get(strref));
}

bool Strings::load_custom_tlk(const std::filesystem::path& path)
{
    unload_custom_tlk();
    custom_.load_from(path);
    if (!custom_.valid()) {
        unload_custom_tlk();
        return false;
    }
    if (custom_.language_id() != global_lang_) {
        LOG_F(WARNING, "tlk language does not match global language: {} != {}",
            to_underlying(custom_.language_id()), to_underlying(global_lang_));
    }

    if (Language::has_feminine(custom_.language_id())) {
        auto fem = path.parent_path() / (path.stem().string() + "f.tlk");
        LOG_F(INFO, "Strings checking for feminine tlk: '{}'", fem);
        if (fs::exists(fem)) {
            customf_.load_from(fem);
            if (!customf_.valid()) {
                unload_custom_tlk();
                return false;
            }
        }
    }
    return true;
}

void Strings::load_dialog_tlk(const std::filesystem::path& path)
{
    dialog_.load_from(path);
    if (dialog_.language_id() != global_lang_) {
        LOG_F(WARNING, "tlk language does not match global language: {} != {}",
            to_underlying(dialog_.language_id()), to_underlying(global_lang_));
    }

    if (Language::has_feminine(dialog_.language_id())) {
        auto fem = path.parent_path() / (path.stem().string() + "f.tlk");
        LOG_F(INFO, "Strings checking for feminine tlk: '{}'", fem);
        if (fs::exists(fem)) {
            dialogf_.load_from(fem);
        }
    }
}

nw::MemoryPool* Strings::pool() noexcept
{
    return &string_pool_;
}

LanguageID Strings::global_language() const noexcept
{
    return global_lang_;
}

void Strings::set_global_language(LanguageID language) noexcept
{
    global_lang_ = language;
}

nlohmann::json Strings::stats() const
{
    nlohmann::json j;
    j["strings service"] = {
        {"total_interned_strings", interned_.size()},
    };
    return j;
}

void Strings::unload_custom_tlk()
{
    custom_.reset(global_lang_);
    customf_.reset(global_lang_);
}

} // namespace nw::kernel

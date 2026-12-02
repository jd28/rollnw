#include "identity.hpp"

#include <nw/server/crypto_primitives.hpp>
#include <nw/util/scope_exit.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

extern "C" void ed25519_publickey_rollnw(const unsigned char sk[32], unsigned char pk[32]);

namespace nw::server {
namespace {

// RFC 8410 Ed25519 PKCS#8 PrivateKeyInfo (v0, 48 bytes total):
// SEQUENCE (46) { INTEGER 0, SEQUENCE { OID 1.3.101.112 }, OCTET STRING (34) { OCTET STRING (32) <seed> } }
constexpr std::array<uint8_t, 16> pkcs8_ed25519_v0_prefix = {
    0x30, 0x2e, 0x02, 0x01, 0x00, 0x30, 0x05, 0x06,
    0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20,
};

// RFC 8410 Ed25519 PKCS#8 OneAsymmetricKey (v1 with public key, 83 bytes total):
// SEQUENCE (81) { INTEGER 1, SEQUENCE { OID 1.3.101.112 }, OCTET STRING (34) { OCTET STRING (32) <seed> }, [1] BIT STRING (33) { 0x00 <pub> } }
constexpr std::array<uint8_t, 16> pkcs8_ed25519_v1_prefix = {
    0x30, 0x51, 0x02, 0x01, 0x01, 0x30, 0x05, 0x06,
    0x03, 0x2b, 0x65, 0x70, 0x04, 0x22, 0x04, 0x20,
};
constexpr std::array<uint8_t, 3> pkcs8_ed25519_v1_pub_tag = {0x81, 0x21, 0x00};

// RFC 8410 Ed25519 SubjectPublicKeyInfo (44 bytes total):
// SEQUENCE (42) { SEQUENCE { OID 1.3.101.112 }, BIT STRING (33) { 0x00 <pub> } }
constexpr std::array<uint8_t, 12> spki_ed25519_prefix = {
    0x30, 0x2a, 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65,
    0x70, 0x03, 0x21, 0x00,
};

constexpr std::string_view pem_begin = "-----BEGIN PRIVATE KEY-----";
constexpr std::string_view pem_end = "-----END PRIVATE KEY-----";

std::string base64_encode(std::span<const uint8_t> input)
{
    constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    for (size_t i = 0; i < input.size(); i += 3) {
        const uint32_t b0 = input[i];
        const uint32_t b1 = (i + 1 < input.size()) ? input[i + 1] : 0u;
        const uint32_t b2 = (i + 2 < input.size()) ? input[i + 2] : 0u;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(table[(triple >> 18) & 0x3fu]);
        out.push_back(table[(triple >> 12) & 0x3fu]);
        out.push_back((i + 1 < input.size()) ? table[(triple >> 6) & 0x3fu] : '=');
        out.push_back((i + 2 < input.size()) ? table[triple & 0x3fu] : '=');
    }
    return out;
}

int base64_value(unsigned char ch) noexcept
{
    if (ch >= 'A' && ch <= 'Z') { return ch - 'A'; }
    if (ch >= 'a' && ch <= 'z') { return ch - 'a' + 26; }
    if (ch >= '0' && ch <= '9') { return ch - '0' + 52; }
    if (ch == '+') { return 62; }
    if (ch == '/') { return 63; }
    return -1;
}

bool base64_decode(std::string_view encoded, std::vector<uint8_t>& out)
{
    out.clear();
    std::string filtered;
    filtered.reserve(encoded.size());
    for (const char ch : encoded) {
        if (ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') { continue; }
        filtered.push_back(ch);
    }
    if (filtered.empty() || (filtered.size() % 4) != 0) { return false; }

    out.reserve((filtered.size() / 4) * 3);
    for (size_t i = 0; i < filtered.size(); i += 4) {
        const unsigned char c0 = static_cast<unsigned char>(filtered[i]);
        const unsigned char c1 = static_cast<unsigned char>(filtered[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(filtered[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(filtered[i + 3]);
        const int v0 = base64_value(c0);
        const int v1 = base64_value(c1);
        if (v0 < 0 || v1 < 0) { return false; }

        const bool pad2 = (c2 == '=');
        const bool pad3 = (c3 == '=');
        if (pad2 && !pad3) { return false; }
        if ((pad2 || pad3) && (i + 4 != filtered.size())) { return false; }

        const int v2 = pad2 ? 0 : base64_value(c2);
        const int v3 = pad3 ? 0 : base64_value(c3);
        if (v2 < 0 || v3 < 0) { return false; }

        // Reject non-canonical trailing padding bits.
        if (pad2 && (v1 & 0x0f) != 0) { return false; }
        if (pad3 && (v2 & 0x03) != 0) { return false; }

        const uint32_t triple = (static_cast<uint32_t>(v0) << 18)
            | (static_cast<uint32_t>(v1) << 12)
            | (static_cast<uint32_t>(v2) << 6)
            | static_cast<uint32_t>(v3);
        out.push_back(static_cast<uint8_t>((triple >> 16) & 0xffu));
        if (!pad2) { out.push_back(static_cast<uint8_t>((triple >> 8) & 0xffu)); }
        if (!pad3) { out.push_back(static_cast<uint8_t>(triple & 0xffu)); }
    }
    return true;
}

std::string spki_fingerprint(const std::array<uint8_t, 32>& pubkey)
{
    std::array<uint8_t, 44> spki{};
    std::copy(spki_ed25519_prefix.begin(), spki_ed25519_prefix.end(), spki.begin());
    std::copy(pubkey.begin(), pubkey.end(), spki.begin() + spki_ed25519_prefix.size());
    return "SHA256:" + detail::sha256_hex(spki);
}

bool parse_ed25519_pkcs8(std::span<const uint8_t> der, std::array<uint8_t, 32>& seed,
    std::array<uint8_t, 32>& pubkey)
{
    if (der.size() == 48
        && std::equal(pkcs8_ed25519_v0_prefix.begin(), pkcs8_ed25519_v0_prefix.end(), der.begin())) {
        std::copy_n(der.begin() + 16, 32, seed.begin());
        ed25519_publickey_rollnw(seed.data(), pubkey.data());
        return true;
    }
    if (der.size() == 83
        && std::equal(pkcs8_ed25519_v1_prefix.begin(), pkcs8_ed25519_v1_prefix.end(), der.begin())
        && std::equal(pkcs8_ed25519_v1_pub_tag.begin(), pkcs8_ed25519_v1_pub_tag.end(), der.begin() + 48)) {
        std::copy_n(der.begin() + 16, 32, seed.begin());
        ed25519_publickey_rollnw(seed.data(), pubkey.data());
        return detail::constant_time_equal(pubkey, der.subspan(51, 32));
    }
    return false;
}

} // namespace

bool create_identity_file(const std::filesystem::path& path,
    std::string& fingerprint, std::string& diagnostic)
{
    fingerprint.clear();
    diagnostic.clear();

    std::array<uint8_t, 32> seed{};
    std::array<uint8_t, 32> pubkey{};
    std::array<uint8_t, 48> der{};
    const auto cleanse_keys = create_scope_exit([&] {
        detail::secure_zero(seed.data(), seed.size());
        detail::secure_zero(der.data(), der.size());
    });

    if (!detail::fill_random_bytes(seed)) {
        diagnostic = "Cannot generate server identity";
        return false;
    }
    ed25519_publickey_rollnw(seed.data(), pubkey.data());

    std::copy(pkcs8_ed25519_v0_prefix.begin(), pkcs8_ed25519_v0_prefix.end(), der.begin());
    std::copy(seed.begin(), seed.end(), der.begin() + pkcs8_ed25519_v0_prefix.size());

    std::string pem;
    pem.reserve(128);
    pem.append(pem_begin);
    pem.push_back('\n');
    pem.append(base64_encode(der));
    pem.push_back('\n');
    pem.append(pem_end);
    pem.push_back('\n');
    const auto cleanse_pem = create_scope_exit([&pem] { detail::secure_zero(pem.data(), pem.size()); });

    std::string result = spki_fingerprint(pubkey);

#ifdef _WIN32
    const int file = _wopen(path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
#else
    const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
#endif
    if (file < 0) {
        diagnostic = "Cannot create server identity; destination must not already exist";
        return false;
    }
    // Preserve a failed partial file for operator inspection; never regenerate
    // over it. Exclusive creation protects an existing identity, including links.
    const auto close_file = create_scope_exit([file] {
#ifdef _WIN32
        _close(file);
#else
        ::close(file);
#endif
    });

    size_t written = 0;
    while (written < pem.size()) {
#ifdef _WIN32
        const auto count = _write(file, pem.data() + written, static_cast<unsigned int>(pem.size() - written));
#else
        const auto count = ::write(file, pem.data() + written, pem.size() - written);
#endif
        if (count < 0 && errno == EINTR) { continue; }
        if (count <= 0) {
            diagnostic = "Cannot write server identity";
            return false;
        }
        written += static_cast<size_t>(count);
    }
#ifdef _WIN32
    const int flushed = _commit(file);
#else
    const int flushed = ::fsync(file);
#endif
    if (flushed != 0) {
        diagnostic = "Cannot flush server identity";
        return false;
    }
    fingerprint = std::move(result);
    return true;
}

bool read_identity_fingerprint(const std::filesystem::path& path,
    std::string& fingerprint, std::string& diagnostic)
{
    fingerprint.clear();
    diagnostic.clear();
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > 4096) {
        diagnostic = "Server identity must be an existing PEM file of 1..4096 bytes";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<size_t>(size), '\0');
    SCOPE_EXIT([&bytes] { detail::secure_zero(bytes.data(), bytes.size()); });
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))) {
        diagnostic = "Cannot read server identity";
        return false;
    }

    const std::string_view text{bytes};
    size_t pos = 0;
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) { ++pos; }
    if (!text.substr(pos).starts_with(pem_begin)) {
        diagnostic = "Server identity must be an unencrypted Ed25519 private key PEM";
        return false;
    }
    pos += pem_begin.size();
    if (pos < text.size() && text[pos] == '\r') { ++pos; }
    if (pos >= text.size() || text[pos] != '\n') {
        diagnostic = "Server identity must be an unencrypted Ed25519 private key PEM";
        return false;
    }
    ++pos;

    const size_t end_pos = text.find(pem_end, pos);
    if (end_pos == std::string_view::npos) {
        diagnostic = "Server identity must be an unencrypted Ed25519 private key PEM";
        return false;
    }
    const std::string_view body = text.substr(pos, end_pos - pos);
    const std::string_view trailing = text.substr(end_pos + pem_end.size());
    for (const char ch : trailing) {
        if (!std::isspace(static_cast<unsigned char>(ch))) {
            diagnostic = "Server identity must contain only one private key";
            return false;
        }
    }

    std::vector<uint8_t> der;
    const auto cleanse_der = create_scope_exit([&der] { detail::secure_zero(der.data(), der.size()); });
    if (!base64_decode(body, der)) {
        diagnostic = "Server identity must be an unencrypted Ed25519 private key PEM";
        return false;
    }

    std::array<uint8_t, 32> seed{};
    std::array<uint8_t, 32> pubkey{};
    const auto cleanse_seed = create_scope_exit([&seed] { detail::secure_zero(seed.data(), seed.size()); });
    if (!parse_ed25519_pkcs8(der, seed, pubkey)) {
        diagnostic = "Server identity must be an Ed25519 private key";
        return false;
    }

    fingerprint = spki_fingerprint(pubkey);
    return true;
}

} // namespace nw::server

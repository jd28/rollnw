#include "identity.hpp"

#include <nw/util/scope_exit.hpp>

#include <openssl/evp.h>
#include <openssl/pem.h>

#include <array>
#include <cctype>
#include <cerrno>
#include <fstream>
#include <memory>

#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace nw::server {
namespace {
using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, decltype(&EVP_PKEY_CTX_free)>;
using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;

bool public_fingerprint(EVP_PKEY* key, std::string& fingerprint, std::string& diagnostic)
{
    size_t private_size = 0;
    if (EVP_PKEY_id(key) != EVP_PKEY_ED25519
        || EVP_PKEY_get_raw_private_key(key, nullptr, &private_size) != 1 || private_size != 32) {
        diagnostic = "Server identity must be an Ed25519 private key";
        return false;
    }
    std::array<unsigned char, 128> der{};
    const int size = i2d_PUBKEY(key, nullptr);
    auto* cursor = der.data();
    std::array<unsigned char, 32> digest{};
    unsigned int digest_size = 0;
    if (size <= 0 || static_cast<size_t>(size) > der.size()
        || i2d_PUBKEY(key, &cursor) != size
        || EVP_Digest(der.data(), static_cast<size_t>(size), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1
        || digest_size != digest.size()) {
        diagnostic = "Cannot compute server identity fingerprint";
        return false;
    }
    constexpr std::string_view hex = "0123456789abcdef";
    fingerprint = "SHA256:";
    for (const auto byte : digest) {
        fingerprint.push_back(hex[byte >> 4]);
        fingerprint.push_back(hex[byte & 15]);
    }
    return true;
}

// Never invoke OpenSSL's interactive password prompt during unattended startup.
int no_password(char*, int, int, void*) { return 0; }
} // namespace

bool create_identity_file(const std::filesystem::path& path,
    std::string& fingerprint, std::string& diagnostic)
{
    fingerprint.clear();
    diagnostic.clear();
    KeyContext context{EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr), EVP_PKEY_CTX_free};
    EVP_PKEY* generated = nullptr;
    if (!context || EVP_PKEY_keygen_init(context.get()) != 1 || EVP_PKEY_keygen(context.get(), &generated) != 1) {
        EVP_PKEY_free(generated);
        diagnostic = "Cannot generate server identity";
        return false;
    }
    const Key key{generated, EVP_PKEY_free};
    const Bio pem{BIO_new(BIO_s_mem()), BIO_free};
    if (!pem || PEM_write_bio_PrivateKey(pem.get(), key.get(), nullptr, nullptr, 0, nullptr, nullptr) != 1) {
        diagnostic = "Cannot encode server identity";
        return false;
    }
    std::string result;
    if (!public_fingerprint(key.get(), result, diagnostic)) { return false; }
    char* bytes = nullptr;
    const auto size = BIO_get_mem_data(pem.get(), &bytes);
    if (size <= 0 || size > 4096) {
        diagnostic = "Invalid encoded server identity size";
        return false;
    }
    const auto cleanse_pem = create_scope_exit([bytes, size] { OPENSSL_cleanse(bytes, static_cast<size_t>(size)); });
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
    while (written < static_cast<size_t>(size)) {
#ifdef _WIN32
        const auto count = _write(file, bytes + written, static_cast<unsigned int>(size) - static_cast<unsigned int>(written));
#else
        const auto count = ::write(file, bytes + written, static_cast<size_t>(size) - written);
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
    SCOPE_EXIT([&bytes] { OPENSSL_cleanse(bytes.data(), bytes.size()); });
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size))) {
        diagnostic = "Cannot read server identity";
        return false;
    }
    const Bio pem{BIO_new_mem_buf(bytes.data(), static_cast<int>(bytes.size())), BIO_free};
    const Key key{pem ? PEM_read_bio_PrivateKey(pem.get(), nullptr, no_password, nullptr) : nullptr, EVP_PKEY_free};
    if (!key) {
        diagnostic = "Server identity must be an unencrypted Ed25519 private key PEM";
        return false;
    }
    char remaining = 0;
    while (BIO_read(pem.get(), &remaining, 1) == 1) {
        if (!std::isspace(static_cast<unsigned char>(remaining))) {
            diagnostic = "Server identity must contain only one private key";
            return false;
        }
    }
    return public_fingerprint(key.get(), fingerprint, diagnostic);
}

} // namespace nw::server

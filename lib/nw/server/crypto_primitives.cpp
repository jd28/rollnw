#include "crypto_primitives.hpp"

#include <array>
#include <bit>
#include <cerrno>
#include <cstring>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#elif defined(__APPLE__)
#include <cstdlib>
#else
#include <sys/random.h>
#endif

namespace nw::server::detail {
namespace {

constexpr std::array<uint32_t, 64> sha256_k = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

void sha256_compress(std::array<uint32_t, 8>& state, const uint8_t block[64]) noexcept
{
    std::array<uint32_t, 64> w{};
    for (size_t i = 0; i < 16; ++i) {
        w[i] = (uint32_t{block[i * 4]} << 24)
            | (uint32_t{block[i * 4 + 1]} << 16)
            | (uint32_t{block[i * 4 + 2]} << 8)
            | uint32_t{block[i * 4 + 3]};
    }
    for (size_t i = 16; i < 64; ++i) {
        const uint32_t s0 = std::rotr(w[i - 15], 7) ^ std::rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = std::rotr(w[i - 2], 17) ^ std::rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    auto [a, b, c, d, e, f, g, h] = state;
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const uint32_t ch = (e & f) ^ (~e & g);
        const uint32_t temp1 = h + s1 + ch + sha256_k[i] + w[i];
        const uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t temp2 = s0 + maj;
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + temp2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

std::string bytes_to_hex(std::span<const uint8_t> data)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string out(data.size() * 2, '0');
    for (size_t i = 0; i < data.size(); ++i) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 15];
    }
    return out;
}

} // namespace

std::array<uint8_t, 32> sha256_bytes(std::span<const uint8_t> input) noexcept
{
    std::array<uint32_t, 8> state = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    const uint8_t* data = input.data();
    size_t remaining = input.size();
    size_t offset = 0;
    while (remaining >= 64) {
        sha256_compress(state, data + offset);
        offset += 64;
        remaining -= 64;
    }

    std::array<uint8_t, 64> tail{};
    if (remaining > 0) {
        std::memcpy(tail.data(), data + offset, remaining);
    }
    tail[remaining] = 0x80u;
    if (remaining >= 56) {
        sha256_compress(state, tail.data());
        tail.fill(0);
    }

    const uint64_t bit_len = uint64_t{input.size()} * 8u;
    for (size_t i = 0; i < 8; ++i) {
        tail[56 + i] = static_cast<uint8_t>((bit_len >> ((7 - i) * 8)) & 0xffu);
    }
    sha256_compress(state, tail.data());

    std::array<uint8_t, 32> digest{};
    for (size_t i = 0; i < 8; ++i) {
        digest[i * 4] = static_cast<uint8_t>((state[i] >> 24) & 0xffu);
        digest[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xffu);
        digest[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xffu);
        digest[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xffu);
    }
    return digest;
}

std::array<uint8_t, 32> sha256_bytes(std::string_view input) noexcept
{
    return sha256_bytes(std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(input.data()), input.size()});
}

std::string sha256_hex(std::span<const uint8_t> input)
{
    const auto digest = sha256_bytes(input);
    return bytes_to_hex(digest);
}

std::string sha256_hex(std::string_view input)
{
    const auto digest = sha256_bytes(input);
    return bytes_to_hex(digest);
}

bool fill_random_bytes(std::span<uint8_t> out) noexcept
{
    if (out.empty()) { return true; }
#ifdef _WIN32
    return BCryptGenRandom(nullptr, out.data(), static_cast<ULONG>(out.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__APPLE__)
    arc4random_buf(out.data(), out.size());
    return true;
#else
    size_t filled = 0;
    while (filled < out.size()) {
        const ssize_t n = ::getrandom(out.data() + filled, out.size() - filled, 0);
        if (n < 0) {
            if (errno == EINTR) { continue; }
            return false;
        }
        if (n == 0) { return false; }
        filled += static_cast<size_t>(n);
    }
    return true;
#endif
}

bool constant_time_equal(std::span<const uint8_t> lhs, std::span<const uint8_t> rhs) noexcept
{
    if (lhs.size() != rhs.size()) { return false; }
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < lhs.size(); ++i) {
        diff = static_cast<uint8_t>(diff | static_cast<uint8_t>(lhs[i] ^ rhs[i]));
    }
    return diff == 0;
}

bool constant_time_equal(std::string_view lhs, std::string_view rhs) noexcept
{
    return constant_time_equal(
        std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(lhs.data()), lhs.size()},
        std::span<const uint8_t>{reinterpret_cast<const uint8_t*>(rhs.data()), rhs.size()});
}

void secure_zero(void* data, size_t size) noexcept
{
    if (!data || size == 0) { return; }
#ifdef _WIN32
    SecureZeroMemory(data, size);
#else
    volatile unsigned char* cursor = static_cast<volatile unsigned char*>(data);
    while (size-- > 0) {
        *cursor++ = 0;
    }
#endif
}

} // namespace nw::server::detail

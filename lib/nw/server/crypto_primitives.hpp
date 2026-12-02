#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace nw::server::detail {

std::array<uint8_t, 32> sha256_bytes(std::span<const uint8_t> input) noexcept;
std::array<uint8_t, 32> sha256_bytes(std::string_view input) noexcept;
std::string sha256_hex(std::span<const uint8_t> input);
std::string sha256_hex(std::string_view input);

bool fill_random_bytes(std::span<uint8_t> out) noexcept;
bool constant_time_equal(std::span<const uint8_t> lhs, std::span<const uint8_t> rhs) noexcept;
bool constant_time_equal(std::string_view lhs, std::string_view rhs) noexcept;
void secure_zero(void* data, size_t size) noexcept;

} // namespace nw::server::detail

#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace nw {

// Exact byte count and XXH3-128 (seed 0), in canonical byte order.
// Noncryptographic mismatch evidence, not authentication or semantic identity.
struct ContentReceipt {
    uint64_t bytes = 0;
    std::array<uint8_t, 16> checksum{};
    bool operator==(const ContentReceipt&) const = default;
};

// Borrow inputs for this call; no allocation or I/O. Mismatched span sizes fail
// before writing output. Byte views must remain valid for the entire call.
bool content_receipts(std::span<const std::string_view> input,
    std::span<ContentReceipt> output) noexcept;
ContentReceipt content_receipt(std::string_view input) noexcept;

} // namespace nw

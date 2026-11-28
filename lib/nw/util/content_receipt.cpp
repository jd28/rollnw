#include "content_receipt.hpp"

#include <algorithm>
#include <xxhash/xxh3.h>

namespace nw {

bool content_receipts(std::span<const std::string_view> input,
    std::span<ContentReceipt> output) noexcept
{
    if (input.size() != output.size()) { return false; }
    for (size_t i = 0; i < input.size(); ++i) {
        XXH128_canonical_t canonical;
        XXH128_canonicalFromHash(&canonical, XXH3_128bits(input[i].data(), input[i].size()));
        output[i].bytes = input[i].size();
        std::copy(std::begin(canonical.digest), std::end(canonical.digest), output[i].checksum.begin());
    }
    return true;
}

ContentReceipt content_receipt(std::string_view input) noexcept
{
    ContentReceipt result;
    content_receipts(std::span{&input, 1}, std::span{&result, 1});
    return result;
}

} // namespace nw

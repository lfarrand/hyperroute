// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/hr_asset_format.hpp"
#include "kr/input_sha256.hpp"

#include <cstdlib>
#include <stdexcept>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace kr::hr_asset;
    HrAssetLimits limits;
    limits.max_file_bytes = 1u << 20;
    limits.max_section_bytes = limits.max_uncompressed_bytes = 4u << 20;
    limits.max_nodes = limits.max_strings = 65536;
    if (!size || size > limits.max_file_bytes)
        return 0;
    std::string bytes(reinterpret_cast<const char*>(data), size);
    try {
        if (detect_hr_asset_kind({}, bytes) == Kind::unknown) {
            // Exercise the syntax codecs without first having to discover the envelope.
            constexpr Kind kinds[]{Kind::schematic, Kind::symbol, Kind::footprint, Kind::project};
            bytes = encode_hr_asset(import_text(kinds[data[0] % 4], bytes.substr(1)), true, limits);
        }
        auto info = inspect_hr_asset_bytes(bytes, limits);
        if (info.kind == Kind::library)
            (void)list_hr_library_members(bytes, limits);
        // Repair the outer hash so payload mutations reach the section readers.
        auto hash = kr::input_sha256(std::string_view(bytes).substr(0, bytes.size() - 40));
        constexpr std::string_view digits = "0123456789abcdef";
        for (std::size_t i = 0; i < 32; ++i)
            bytes[bytes.size() - 40 + i] =
                static_cast<char>(digits.find(hash[2 * i]) * 16 + digits.find(hash[2 * i + 1]));
        verify_hr_asset_bytes(bytes, limits);
    } catch (const std::runtime_error&) {
        return 0; // Rejected input.
    } catch (const std::invalid_argument&) {
        return 0; // Invalid text import.
    }
    return 0;
}

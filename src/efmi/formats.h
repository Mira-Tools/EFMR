#pragma once
#include <cstdint>
#include <string_view>

namespace ef {
// DXGI formats by number, without the DXGI_FORMAT_ prefix and in lower
// case. A block holds four by four texels.
struct DxgiFormat {
    std::string_view name;
    uint8_t bytes{};
    bool block{};
};
const DxgiFormat *dxgi_info(uint32_t code);
// The number behind a name or a decimal number. Zero, the number of
// UNKNOWN, for everything else.
uint16_t dxgi_code(std::string_view name);
}

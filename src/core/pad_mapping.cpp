#include "core/pad_mapping.hpp"

namespace bmx {

uint32_t keyTableToGameBits(const uint8_t* table, const uint8_t* keys) {
    // The game bit of each input index of the device poll.
    static constexpr struct { uint8_t index; uint32_t bit; } kBits[] = {
        {4, gameinput::kLeft},   {5, gameinput::kRight}, {6, gameinput::kUp},     {7, gameinput::kDown},
        {8, gameinput::kGrind}, {9, gameinput::kTrick}, {10, gameinput::kModifier}, {11, gameinput::kJump},
        {12, gameinput::kEsc},   {13, gameinput::kEnter},         {14, gameinput::kSpinLeft},    {15, gameinput::kSpinRight},
        {16, gameinput::kL2},    {17, gameinput::kR2},   {20, gameinput::kPause}, {21, gameinput::kSelect},
    };
    uint32_t bits = 0;
    for (const uint8_t* k = table; k[0] != 0xFF; k += 2) {
        if (!(keys[k[0]] & 0x80)) continue;
        for (const auto& b : kBits)
            if (b.index == k[1]) bits |= b.bit;
    }
    return bits;
}

}  // namespace bmx

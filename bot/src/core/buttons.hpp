#pragma once

#include <array>
#include <cstdint>

// The set of held buttons of both players as a bit mask.
namespace buttons {
    using Mask = uint8_t;

    inline constexpr Mask JUMP = 1 << 0;
    inline constexpr Mask LEFT = 1 << 1;
    inline constexpr Mask RIGHT = 1 << 2;
    inline constexpr Mask JUMP2 = 1 << 3;
    inline constexpr Mask LEFT2 = 1 << 4;
    inline constexpr Mask RIGHT2 = 1 << 5;

    struct Button {
        Mask bit;
        int id;  // GD's PlayerButton
        bool player2;
    };

    inline constexpr std::array<Button, 6> ALL{{
        {JUMP, 1, false}, {LEFT, 2, false}, {RIGHT, 3, false},
        {JUMP2, 1, true}, {LEFT2, 2, true}, {RIGHT2, 3, true},
    }};
}

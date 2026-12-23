#pragma once

#include "buttons.hpp"

#include <cstddef>
#include <vector>

namespace macro {
    // `frame` is GJGameState::m_currentProgress, which counts 480 per second since 2.208.
    struct Input {
        uint32_t frame = 0;
        int button = 1;
        bool player2 = false;
        bool down = false;

        bool operator==(Input const&) const = default;
    };

    // Appends the presses and releases that turn `from` into `to`.
    inline void appendChanges(std::vector<Input>& inputs, uint32_t frame, buttons::Mask from, buttons::Mask to) {
        for (auto const& button : buttons::ALL) {
            if ((from ^ to) & button.bit) {
                inputs.push_back({frame, button.id, button.player2, (to & button.bit) != 0});
            }
        }
    }

    // The next input of the same button after `index`, or inputs.size().
    inline size_t nextOfSameButton(std::vector<Input> const& inputs, size_t index) {
        for (size_t i = index + 1; i < inputs.size(); ++i) {
            if (inputs[i].button == inputs[index].button && inputs[i].player2 == inputs[index].player2) {
                return i;
            }
        }
        return inputs.size();
    }
}

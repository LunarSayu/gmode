#include "../src/core/input.hpp"
#include "test.hpp"

using macro::Input;

TEST(append_changes_presses_and_releases) {
    std::vector<Input> inputs;
    macro::appendChanges(inputs, 40, buttons::LEFT | buttons::JUMP, buttons::RIGHT | buttons::JUMP);
    CHECK((inputs == std::vector<Input>{{40, 2, false, false}, {40, 3, false, true}}));
}

TEST(append_changes_tells_players_apart) {
    std::vector<Input> inputs;
    macro::appendChanges(inputs, 8, 0, buttons::JUMP | buttons::JUMP2);
    CHECK((inputs == std::vector<Input>{{8, 1, false, true}, {8, 1, true, true}}));
}

TEST(append_changes_without_change_adds_nothing) {
    std::vector<Input> inputs;
    macro::appendChanges(inputs, 8, buttons::RIGHT, buttons::RIGHT);
    CHECK(inputs.empty());
}

TEST(next_of_same_button_skips_other_buttons) {
    std::vector<Input> inputs{{0, 1, false, true}, {4, 3, false, true}, {8, 1, true, true}, {12, 1, false, false}};
    CHECK(macro::nextOfSameButton(inputs, 0) == 3);
    CHECK(macro::nextOfSameButton(inputs, 1) == inputs.size());
    CHECK(macro::nextOfSameButton(inputs, 3) == inputs.size());
}

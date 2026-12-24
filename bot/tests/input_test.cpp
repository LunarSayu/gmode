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

TEST(due_inputs_go_in_at_the_first_tick_that_reaches_them) {
    std::vector<Input> inputs{{0, 1, false, true}, {6, 1, false, false}, {6, 3, false, true}, {12, 1, false, true}};
    size_t next = 0;
    auto held = macro::applyDue(inputs, next, 0, 0);
    CHECK(held == buttons::JUMP && next == 1);
    held = macro::applyDue(inputs, next, 4, held);
    CHECK(held == buttons::JUMP && next == 1);
    // A tick that steps over a frame still takes its inputs.
    held = macro::applyDue(inputs, next, 8, held);
    CHECK(held == buttons::RIGHT && next == 3);
}

TEST(next_of_same_button_skips_other_buttons) {
    std::vector<Input> inputs{{0, 1, false, true}, {4, 3, false, true}, {8, 1, true, true}, {12, 1, false, false}};
    CHECK(macro::nextOfSameButton(inputs, 0) == 3);
    CHECK(macro::nextOfSameButton(inputs, 1) == inputs.size());
    CHECK(macro::nextOfSameButton(inputs, 3) == inputs.size());
}

namespace {
    std::array<Input, 2> pairAt(uint32_t frame) {
        return {Input{frame, 1, false, true}, Input{frame + 4, 1, false, false}};
    }
}

TEST(put_back_takes_the_last_pairs_before_the_frame) {
    std::vector<Input> inputs{{50, 1, false, true}, {54, 1, false, false}};
    std::vector removed{pairAt(10), pairAt(80), pairAt(30), pairAt(20)};
    CHECK(macro::putBack(inputs, removed, 60, 2) == 2);
    CHECK((inputs == std::vector<Input>{{20, 1, false, true}, {24, 1, false, false}, {30, 1, false, true},
        {34, 1, false, false}, {50, 1, false, true}, {54, 1, false, false}}));
    CHECK((removed == std::vector{pairAt(10), pairAt(80)}));
}

TEST(put_back_stops_when_nothing_is_left_before_the_frame) {
    std::vector<Input> inputs;
    std::vector removed{pairAt(10), pairAt(80)};
    CHECK(macro::putBack(inputs, removed, 60, 8) == 1);
    CHECK(macro::putBack(inputs, removed, 60, 8) == 0);
    CHECK(inputs.size() == 2);
}

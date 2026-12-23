#pragma once

#include <string>

// What to look for on the game's server, and how the game writes it in a search request.
namespace queue {
    // Auto levels play themselves; in Solve mode the bot has to find the inputs.
    enum class Mode { Auto, Solve };
    enum class Difficulty { Any, Easy, Normal, Hard, Harder, Insane, Demon };
    enum class Length { ShortestFirst, Tiny, Short, Medium, Long, XL, Platformer };

    struct Filter {
        Mode mode = Mode::Auto;
        Difficulty difficulty = Difficulty::Any;
        Length length = Length::ShortestFirst;

        bool operator==(Filter const&) const = default;
    };

    // GameLevelManager::getDifficultyStr: "-3" is auto, "-2" is demon, 1 to 5 are easy to insane, "-" is any.
    inline std::string difficultyCode(Filter const& filter) {
        if (filter.mode == Mode::Auto) {
            return "-3";
        }
        switch (filter.difficulty) {
            case Difficulty::Any: return "-";
            case Difficulty::Demon: return "-2";
            default: return std::to_string(static_cast<int>(filter.difficulty));
        }
    }

    // ShortestFirst searches tiny to XL one after another; any other length is a single stage.
    inline int stageCount(Length length) {
        return length == Length::ShortestFirst ? 5 : 1;
    }

    // GameLevelManager::getLengthStr: 0 is tiny, 4 is XL, 5 is platformer.
    inline std::string lengthCode(Length length, int stage) {
        return std::to_string(length == Length::ShortestFirst ? stage : static_cast<int>(length) - 1);
    }
}

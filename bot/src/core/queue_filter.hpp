#pragma once

#include <string>

// What to look for on the game's server, and how the game writes it in a search request.
namespace queue {
    // Auto levels play themselves; in Solve mode the bot has to find the inputs.
    enum class Mode { Auto, Solve };
    enum class Difficulty { Any, Easy, Normal, Hard, Harder, Insane, Demon };
    enum class Length { ShortestFirst, Any, Tiny, Short, Medium, Long, XL, Platformer };

    struct Filter {
        Mode mode = Mode::Auto;
        Difficulty difficulty = Difficulty::Any;
        Length length = Length::ShortestFirst;

        bool operator==(Filter const&) const = default;
    };

    // One search on the server. A filter may take several, one after another.
    struct Search {
        // Words in the name; empty lists the most downloaded levels.
        std::string query = "";
        // GameLevelManager::getDifficultyStr: "-3" is auto, "-2" is demon, 1 to 5 are easy to insane, "-" is any.
        std::string difficulty = "-";
        // GameLevelManager::getLengthStr: 0 is tiny, 4 is XL, 5 is platformer, "-" is any.
        std::string length = "-";
        bool unratedOnly = false;

        bool operator==(Search const&) const = default;
    };

    // Only moderators can give a level the auto difficulty, so unrated auto levels are found by their name.
    inline int searchesPerLength(Mode mode) {
        return mode == Mode::Auto ? 2 : 1;
    }

    // ShortestFirst goes from tiny to XL.
    inline int stageCount(Filter const& filter) {
        return searchesPerLength(filter.mode) * (filter.length == Length::ShortestFirst ? 5 : 1);
    }

    inline Search searchAt(Filter const& filter, int stage) {
        bool automatic = filter.mode == Mode::Auto;
        Search search;
        if (automatic && stage % 2 == 1) {
            search.query = "auto";
            search.unratedOnly = true;
        } else if (automatic) {
            search.difficulty = "-3";
        } else if (filter.difficulty == Difficulty::Demon) {
            search.difficulty = "-2";
        } else if (filter.difficulty != Difficulty::Any) {
            search.difficulty = std::to_string(static_cast<int>(filter.difficulty));
        }
        if (filter.length == Length::ShortestFirst) {
            search.length = std::to_string(stage / searchesPerLength(filter.mode));
        } else if (filter.length != Length::Any) {
            search.length = std::to_string(static_cast<int>(filter.length) - static_cast<int>(Length::Tiny));
        } else if (automatic) {
            // Everything but platformers: they do not play themselves.
            search.length = "0,1,2,3,4";
        }
        return search;
    }
}

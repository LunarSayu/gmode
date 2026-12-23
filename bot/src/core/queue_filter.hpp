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
        // Auto mode only: after the auto levels, let the bot beat easy and then normal ones.
        bool easyAfterAuto = true;

        bool operator==(Filter const&) const = default;
    };

    // How the levels of a search are played.
    enum class Plan {
        // By themselves; a level that kills the player is skipped.
        Watch,
        // By themselves; the bot takes over if the level kills the player.
        WatchThenSolve,
        Solve,
    };

    // One search on the server. A filter may take several, one after another.
    struct Search {
        // Words in the name; empty lists the most downloaded levels.
        std::string query = "";
        // GameLevelManager::getDifficultyStr: "-3" is auto, "-2" is demon, 1 to 5 are easy to insane, "-" is any.
        std::string difficulty = "-";
        // GameLevelManager::getLengthStr: 0 is tiny, 4 is XL, 5 is platformer, "-" is any.
        std::string length = "-";
        bool ratedOnly = false;
        bool unratedOnly = false;
        // The server takes this for "rated only" as well, so it finds nothing together with unratedOnly.
        bool uncompletedOnly = true;
        Plan plan = Plan::Solve;

        bool operator==(Search const&) const = default;
    };

    // How many lengths ShortestFirst goes through, from tiny on. Easy levels stop at medium: long ones take the
    // bot too much time.
    inline constexpr int AUTO_LENGTHS = 5;
    inline constexpr int EASY_LENGTHS = 3;

    // Auto mode searches twice per length: only moderators can give a level the auto difficulty, so unrated auto
    // levels are found by their name.
    inline int autoStages(Length length) {
        return 2 * (length == Length::ShortestFirst ? AUTO_LENGTHS : 1);
    }

    inline int stageCount(Filter const& filter) {
        bool shortest = filter.length == Length::ShortestFirst;
        if (filter.mode == Mode::Solve) {
            return shortest ? AUTO_LENGTHS : 1;
        }
        return autoStages(filter.length) + (filter.easyAfterAuto ? 2 * (shortest ? EASY_LENGTHS : 1) : 0);
    }

    inline Search searchAt(Filter const& filter, int stage) {
        bool automatic = filter.mode == Mode::Auto;
        bool shortest = filter.length == Length::ShortestFirst;
        // Of the lengths ShortestFirst goes through.
        int length = stage;
        Search search;
        if (int easyStage = stage - autoStages(filter.length); automatic && easyStage >= 0) {
            int lengths = shortest ? EASY_LENGTHS : 1;
            auto difficulty = easyStage < lengths ? Difficulty::Easy : Difficulty::Normal;
            search.difficulty = std::to_string(static_cast<int>(difficulty));
            search.ratedOnly = true;
            length = easyStage % lengths;
        } else if (automatic) {
            length = stage / 2;
            if (stage % 2 == 0) {
                search.difficulty = "-3";
                search.plan = Plan::WatchThenSolve;
            } else {
                search.query = "auto";
                search.unratedOnly = true;
                search.uncompletedOnly = false;
                search.plan = Plan::Watch;
            }
        } else if (filter.difficulty == Difficulty::Demon) {
            search.difficulty = "-2";
        } else if (filter.difficulty != Difficulty::Any) {
            search.difficulty = std::to_string(static_cast<int>(filter.difficulty));
        }
        if (shortest) {
            search.length = std::to_string(length);
        } else if (filter.length != Length::Any) {
            search.length = std::to_string(static_cast<int>(filter.length) - static_cast<int>(Length::Tiny));
        } else if (automatic) {
            // Everything but platformers: they do not play themselves.
            search.length = "0,1,2,3,4";
        }
        return search;
    }
}

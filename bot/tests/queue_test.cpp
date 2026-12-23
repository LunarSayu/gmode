#include "../src/core/queue_save.hpp"
#include "test.hpp"

using namespace queue;
using Type = Command::Type;

namespace {
    // Drives a queue the way level_queue.cpp does, with an instant game behind it.
    struct Game {
        Queue queue;
        double now = 0;
        bool sceneFree = true;

        Command tick(double seconds = 1) {
            now += seconds;
            return queue.update(now, sceneFree);
        }

        // Ticks until the queue wants something or nothing happened for `limit` seconds.
        Command next(double limit = 2000) {
            for (double end = now + limit; now < end;) {
                if (auto command = tick(); command.type != Type::None) {
                    return command;
                }
            }
            return {};
        }

        // From the download command to the running level.
        bool open(int id) {
            auto command = next();
            if (command.type == Type::Download && command.id == id) {
                queue.downloaded(id);
                command = next();
            }
            queue.levelStarted();
            return command.type == Type::Open && command.id == id;
        }
    };

    std::vector<Level> levels(int first, int count) {
        std::vector<Level> result;
        for (int id = first; id < first + count; ++id) {
            result.push_back({.id = id, .name = "level " + std::to_string(id)});
        }
        return result;
    }

    Settings tiny(int goal = 1000) {
        return {.filter = {.length = Length::Tiny}, .goal = goal};
    }
}

TEST(queue_filter_codes) {
    CHECK(difficultyCode({}) == "-3");
    CHECK(difficultyCode({.mode = Mode::Auto, .difficulty = Difficulty::Hard}) == "-3");
    CHECK(difficultyCode({.mode = Mode::Solve}) == "-");
    CHECK(difficultyCode({.mode = Mode::Solve, .difficulty = Difficulty::Easy}) == "1");
    CHECK(difficultyCode({.mode = Mode::Solve, .difficulty = Difficulty::Insane}) == "5");
    CHECK(difficultyCode({.mode = Mode::Solve, .difficulty = Difficulty::Demon}) == "-2");
    CHECK(lengthCode(Length::ShortestFirst, 0) == "0");
    CHECK(lengthCode(Length::ShortestFirst, 4) == "4");
    CHECK(lengthCode(Length::Tiny, 0) == "0");
    CHECK(lengthCode(Length::Platformer, 0) == "5");
}

TEST(queue_plays_levels_up_to_the_goal) {
    Game game;
    game.queue.start(tiny(2));
    CHECK(game.next().type == Type::Search);
    game.queue.pageFound(levels(1, 10), 500);
    for (int id : {1, 2}) {
        CHECK(game.open(id));
        game.queue.levelCompleted(id, true);
        game.sceneFree = false;
        CHECK(game.tick().type == Type::Leave);
        game.sceneFree = true;
    }
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.save().status == Status::Finished);
    CHECK(game.queue.save().completed == 2);
    CHECK((game.queue.save().recent.front() == Entry{2, "level 2", true, ""}));
}

TEST(queue_skips_known_levels) {
    Game game;
    game.queue.start(tiny());
    game.next();
    auto found = levels(1, 3);
    found[0].completed = true;
    found[1].downloaded = true;
    game.queue.pageFound(found, 500);
    auto command = game.next();
    CHECK(command.type == Type::Open && command.id == 2);
}

TEST(queue_waits_between_requests) {
    Game game;
    game.queue.start(tiny());
    CHECK(game.tick().type == Type::Search);
    CHECK(game.next(30).type == Type::None);
    game.queue.pageFound(levels(1, 10), 500);
    double answered = game.now;
    CHECK(game.next().type == Type::Download);
    CHECK(game.now - answered >= REQUEST_GAP);
}

TEST(queue_backs_off_and_recovers) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    double pause = 0;
    for (int i = 0; i < 12; ++i) {
        CHECK(game.next().type == Type::Download);
        double failed = game.now;
        game.queue.downloadFailed();
        CHECK(game.queue.secondsToRequest() >= pause);
        CHECK(game.queue.secondsToRequest() <= MAX_BACKOFF);
        pause = game.queue.secondsToRequest();
        CHECK(game.tick().type == Type::None);
        CHECK(game.now > failed);
    }
    CHECK(pause == MAX_BACKOFF);
    // Four levels failed three times each; none of them is the level's fault.
    CHECK(game.queue.save().skipped.empty());
    CHECK(game.next().id == 5);
    game.queue.downloaded(5);
    CHECK(game.queue.failures() == 0);
}

TEST(queue_gives_up_on_a_silent_request) {
    Game game;
    game.queue.start(tiny());
    CHECK(game.next().type == Type::Search);
    CHECK(game.next(REPLY_TIMEOUT - 1).type == Type::None);
    CHECK(game.queue.failures() == 0);
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.failures() == 1);
}

TEST(queue_asks_for_the_same_page_while_it_brings_new_levels) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 1), 500);
    game.open(1);
    game.queue.levelCompleted(1, true);
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.save().page == 0);
    game.queue.pageFound({}, 500);
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.save().page == 1);
}

TEST(queue_goes_from_short_to_long) {
    Game game;
    game.queue.start({});
    for (int stage = 0; stage < 5; ++stage) {
        CHECK(game.next().type == Type::Search);
        CHECK(game.queue.save().stage == stage);
        game.queue.pageFound({}, 0);
    }
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.save().status == Status::Finished);
}

TEST(queue_takes_repeated_silence_for_an_empty_search) {
    Game game;
    game.queue.start(tiny());
    for (int i = 0; i < MAX_TRIES; ++i) {
        CHECK(game.next().type == Type::Search);
        game.queue.searchFailed();
    }
    CHECK(game.next().type == Type::None);
    CHECK(game.queue.save().status == Status::Paused);
}

TEST(queue_keeps_trying_when_more_levels_are_known) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound({}, 500);
    for (int i = 0; i < MAX_TRIES + 2; ++i) {
        CHECK(game.next().type == Type::Search);
        game.queue.searchFailed();
    }
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.save().page == 1);
}

TEST(queue_skips_a_level_that_kills) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    for (int i = 0; i < MAX_DEATHS; ++i) {
        CHECK(game.queue.step() == Step::Play);
        game.queue.playerDied();
    }
    CHECK(game.queue.step() == Step::Leave);
    CHECK(game.queue.save().skipped.contains(1));
    CHECK(game.queue.save().completed == 0);
    CHECK(game.open(2));
}

TEST(queue_skips_a_level_that_never_ends) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    game.tick(AUTO_PLAY_LIMIT + 1);
    CHECK(game.queue.save().skipped.contains(1));
}

TEST(queue_stops_when_the_game_does_not_count) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    for (int id = 1; id <= MAX_UNCOUNTED; ++id) {
        CHECK(game.open(id));
        game.queue.levelCompleted(id, false);
    }
    CHECK(game.queue.save().status == Status::Paused);
    CHECK(game.queue.save().completed == 0);
}

TEST(queue_replays_the_level_after_a_pause) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    game.queue.pause("test");
    CHECK(game.next(60).type == Type::None);
    game.queue.resume(tiny());
    // Already downloaded, so no second request.
    auto command = game.next();
    CHECK(command.type == Type::Open && command.id == 1);
}

TEST(queue_counts_a_level_completed_during_a_pause) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    game.queue.pause("test");
    game.queue.levelCompleted(1, true);
    CHECK(game.queue.save().completed == 1);
    game.queue.resume(tiny());
    CHECK(game.open(2));
}

TEST(queue_never_sends_two_requests_at_once) {
    Game game;
    game.queue.start(tiny());
    CHECK(game.next().type == Type::Search);
    game.queue.pause("test");
    game.queue.resume(tiny());
    CHECK(game.next(REPLY_TIMEOUT / 2).type == Type::None);
    game.queue.pageFound(levels(1, 10), 500);
    CHECK(game.next().type == Type::Search);
}

TEST(queue_starts_over_with_another_filter_only) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound({}, 500);
    game.next();
    CHECK(game.queue.save().page == 1);
    game.queue.pause("test");
    game.queue.resume(tiny(5));
    CHECK(game.queue.save().page == 1);
    CHECK(game.queue.save().settings.goal == 5);
    game.queue.pause("test");
    game.queue.resume({.filter = {.length = Length::Short}});
    CHECK(game.queue.save().page == 0);
}

TEST(queue_save_survives_a_restart_paused) {
    Save save;
    save.settings = {.filter = {Mode::Solve, Difficulty::Harder, Length::Long}, .goal = 7, .timeLimit = 90, .coins = true};
    save.status = Status::Running;
    save.completed = 3;
    save.page = 4;
    save.skipped = {5, 9};
    save.recent = {{9, "tab\there", false, "причина"}, {8, "", true, ""}};
    auto loaded = parse(serialize(save));
    CHECK(loaded.has_value());
    CHECK(loaded->settings.filter == save.settings.filter);
    CHECK(loaded->settings.goal == 7 && loaded->settings.timeLimit == 90 && loaded->settings.coins);
    CHECK(loaded->completed == 3 && loaded->page == 4 && loaded->skipped == save.skipped);
    CHECK((loaded->recent == std::deque<Entry>{{9, "tab here", false, "причина"}, {8, "", true, ""}}));
    Queue queue(*loaded);
    CHECK(queue.save().status == Status::Paused);
    CHECK(queue.update(1, true).type == Type::None);
}

TEST(queue_save_ignores_damage) {
    CHECK(!parse(""));
    CHECK(!parse("something else"));
    auto loaded = parse(std::string(SAVE_HEADER) + "\nmode\t9\ngoal\t-5\ngoal\nlimit\tabc\npage\t2\nstage\t99\nrecent\t1\r\n");
    CHECK(loaded.has_value());
    CHECK(loaded->settings.filter.mode == Mode::Auto);
    CHECK(loaded->settings.goal == 1000 && loaded->settings.timeLimit == 300);
    CHECK(loaded->page == 2 && loaded->stage == 0 && loaded->recent.empty());
}

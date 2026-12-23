#include "../src/core/queue_save.hpp"
#include "test.hpp"

using namespace queue;
using Type = Command::Type;

namespace {
    // Drives a queue the way level_queue.cpp does, with an instant game behind it.
    struct Game {
        Queue queue;
        double now = 0;
        Scene scene;

        Command tick(double seconds = 1) {
            now += seconds;
            return queue.update(now, scene);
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

    Scene inLevel(int id) {
        return {Scene::Type::Level, id};
    }

    Settings tiny(int goal = 1000) {
        return {.filter = {.length = Length::Tiny}, .goal = goal};
    }
}

TEST(queue_searches_by_difficulty_and_length) {
    auto search = [](Difficulty difficulty, Length length) {
        return searchAt({Mode::Solve, difficulty, length}, 0);
    };
    CHECK((search(Difficulty::Any, Length::Any) == Search{}));
    CHECK((search(Difficulty::Easy, Length::Tiny) == Search{.difficulty = "1", .length = "0"}));
    CHECK((search(Difficulty::Insane, Length::XL) == Search{.difficulty = "5", .length = "4"}));
    CHECK((search(Difficulty::Demon, Length::Platformer) == Search{.difficulty = "-2", .length = "5"}));
    CHECK(stageCount({.mode = Mode::Solve}) == 5);
    CHECK(searchAt({.mode = Mode::Solve}, 4).length == "4");
}

TEST(queue_searches_auto_levels_by_difficulty_and_by_name) {
    CHECK((searchAt({}, 0) == Search{.difficulty = "-3", .length = "0", .plan = Plan::WatchThenSolve}));
    CHECK((searchAt({}, 1) == Search{.query = "auto", .length = "0", .unratedOnly = true, .uncompletedOnly = false, .plan = Plan::Watch}));
    CHECK((searchAt({}, 9) == Search{.query = "auto", .length = "4", .unratedOnly = true, .uncompletedOnly = false, .plan = Plan::Watch}));
    CHECK((searchAt({.length = Length::Any}, 0) == Search{.difficulty = "-3", .length = "0,1,2,3,4", .plan = Plan::WatchThenSolve}));
    CHECK(stageCount({.easyAfterAuto = false}) == 10);
    CHECK(stageCount({.length = Length::Any, .easyAfterAuto = false}) == 2);
}

TEST(queue_searches_easy_and_normal_levels_after_auto_ones) {
    CHECK(stageCount({}) == 16);
    CHECK((searchAt({}, 10) == Search{.difficulty = "1", .length = "0", .ratedOnly = true}));
    CHECK((searchAt({}, 12) == Search{.difficulty = "1", .length = "2", .ratedOnly = true}));
    CHECK((searchAt({}, 13) == Search{.difficulty = "2", .length = "0", .ratedOnly = true}));
    CHECK((searchAt({}, 15) == Search{.difficulty = "2", .length = "2", .ratedOnly = true}));
    Filter filter{.length = Length::Long};
    CHECK(stageCount(filter) == 4);
    CHECK((searchAt(filter, 2) == Search{.difficulty = "1", .length = "3", .ratedOnly = true}));
    CHECK((searchAt(filter, 3) == Search{.difficulty = "2", .length = "3", .ratedOnly = true}));
}

TEST(queue_plays_levels_up_to_the_goal) {
    Game game;
    game.queue.start(tiny(2));
    CHECK(game.next().type == Type::Search);
    game.queue.pageFound(levels(1, 10), 500);
    for (int id : {1, 2}) {
        CHECK(game.open(id));
        game.queue.levelCompleted(id, true);
        game.scene = inLevel(id);
        CHECK(game.tick().type == Type::Leave);
        game.scene = {};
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
        game.queue.downloadFailed(false);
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

// The search by name keeps completed levels in its pages.
TEST(queue_leaves_a_page_of_the_name_search_after_one_look) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound({}, 0);
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.save().stage == 1);
    game.queue.pageFound(levels(1, 1), 9999);
    game.open(1);
    game.queue.levelCompleted(1, true);
    CHECK(game.next().type == Type::Search);
    CHECK(game.queue.save().page == 1);
}

TEST(queue_goes_from_short_to_long) {
    Game game;
    game.queue.start({});
    for (int stage = 0; stage < stageCount({}); ++stage) {
        CHECK(game.next().type == Type::Search);
        CHECK(game.queue.save().stage == stage);
        game.queue.pageFound({}, 0);
    }
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.save().status == Status::Finished);
}

TEST(queue_moves_on_soon_when_the_server_has_nothing) {
    Game game;
    game.queue.start({});
    game.next();
    game.queue.searchFailed(false);
    double started = game.now;
    for (int i = 0; i < 2 * MAX_EMPTY; ++i) {
        CHECK(game.next().type == Type::Search);
        CHECK(game.queue.save().stage == i / MAX_EMPTY);
        game.queue.searchFailed(true);
        // The pause of the failure before does not carry over.
        CHECK(game.queue.secondsToRequest() == REQUEST_GAP);
        CHECK(game.queue.failures() == 0);
    }
    CHECK(game.queue.save().stage == 2);
    CHECK(game.now - started < 60);
}

TEST(queue_does_not_take_a_dead_connection_for_an_empty_search) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound({}, 500);
    for (int i = 0; i < 2 * MAX_SILENT; ++i) {
        CHECK(game.next().type == Type::Search);
        game.queue.searchFailed(false);
    }
    CHECK(game.queue.running());
    CHECK(game.queue.save().stage == 0 && game.queue.save().page == 1);
    CHECK(game.queue.secondsToRequest() == MAX_BACKOFF);
}

TEST(queue_pauses_when_the_server_never_answers) {
    Game game;
    game.queue.start(tiny());
    for (int i = 0; i < MAX_SILENT; ++i) {
        CHECK(game.next().type == Type::Search);
        game.queue.searchFailed(false);
    }
    CHECK(game.queue.save().status == Status::Paused);
}

TEST(queue_goes_back_from_a_saved_page_behind_the_end) {
    Save save;
    save.settings = tiny();
    save.status = Status::Paused;
    save.page = 3;
    Game game;
    game.queue = Queue(save);
    game.queue.resume(tiny());
    for (int i = 0; i < 2 * MAX_EMPTY; ++i) {
        CHECK(game.next().type == Type::Search);
        CHECK(game.queue.save().page == (i < MAX_EMPTY ? 3 : 0));
        CHECK(game.queue.save().stage == 0);
        game.queue.searchFailed(true);
    }
    CHECK(game.queue.save().stage == 1);
}

TEST(queue_gives_a_deadly_auto_level_to_the_bot) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    for (int i = 0; i < MAX_DEATHS; ++i) {
        CHECK(game.tick().type == Type::None);
        game.queue.playerDied();
    }
    CHECK(game.tick().type == Type::Solve);
    CHECK(game.tick().type == Type::None);
    CHECK(game.queue.solveLimit() == AUTO_SOLVE_LIMIT);
    CHECK(game.queue.step() == Step::Play);
    CHECK(game.queue.save().skipped.empty());
    // After a pause the bot plays it right away.
    game.queue.pause("test");
    game.queue.resume(tiny());
    CHECK(game.open(1));
    CHECK(game.tick().type == Type::Solve);
    game.queue.levelFailed("no path");
    CHECK(game.queue.save().skipped.contains(1));
    CHECK(game.open(2));
    CHECK(game.tick().type == Type::None);
}

TEST(queue_skips_a_deadly_level_found_by_name) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound({}, 0);
    game.next();
    CHECK(game.queue.save().stage == 1);
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    for (int i = 0; i < MAX_DEATHS; ++i) {
        game.queue.playerDied();
    }
    CHECK(game.queue.save().skipped.contains(1));
}

TEST(queue_solves_easy_levels_after_the_auto_ones) {
    Game game;
    game.queue.start(tiny(1));
    for (int stage = 0; stage < autoStages(Length::Tiny); ++stage) {
        game.next();
        game.queue.pageFound({}, 0);
    }
    CHECK(game.next().type == Type::Search);
    game.queue.pageFound(levels(1, 10), 500);
    CHECK(game.open(1));
    CHECK(game.tick().type == Type::Solve);
    game.queue.levelCompleted(1, true);
    game.next(60);
    CHECK(game.queue.save().status == Status::Finished);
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
    save.settings = {.filter = {Mode::Solve, Difficulty::Harder, Length::Long, false}, .goal = 7, .timeLimit = 90, .coins = true};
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
    CHECK(queue.update(1, {}).type == Type::None);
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

TEST(queue_waits_for_the_user_to_leave_their_level) {
    Game game;
    game.scene = inLevel(77);
    game.queue.start(tiny());
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.blocked());
    game.scene = {Scene::Type::Editor};
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.blocked());
    game.scene = {};
    CHECK(game.next().type == Type::Search);
    CHECK(!game.queue.blocked());
}

TEST(queue_leaves_its_own_level_after_a_new_start) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    game.scene = inLevel(1);
    game.queue.stop();
    CHECK(game.tick().type == Type::None);
    CHECK(game.queue.opened() == 1);
    game.queue.start(tiny());
    CHECK(game.tick().type == Type::Leave);
    CHECK(!game.queue.blocked());
}

TEST(queue_does_not_take_a_level_reopened_by_the_user_for_its_own) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.open(1);
    game.scene = inLevel(1);
    game.tick();
    game.queue.pause("test");
    game.scene = {};
    game.tick();
    CHECK(game.queue.opened() == 0);
    game.scene = inLevel(1);
    game.queue.resume(tiny());
    CHECK(game.next(60).type == Type::None);
    CHECK(game.queue.blocked());
}

TEST(queue_does_not_open_over_the_users_level) {
    Game game;
    game.queue.start(tiny());
    game.next();
    game.queue.pageFound(levels(1, 10), 500);
    game.next();
    game.scene = inLevel(77);
    game.queue.downloaded(1);
    CHECK(game.next(60).type == Type::None);
    game.scene = {};
    CHECK(game.next().type == Type::Open);
}

TEST(queue_save_of_the_first_version_gives_skipped_levels_another_chance) {
    auto loaded = parse("gmode-queue 1\ncompleted\t9\nstage\t4\npage\t2\nskip\t72131\n");
    CHECK(loaded.has_value());
    CHECK(loaded->completed == 9);
    CHECK(loaded->skipped.empty() && loaded->stage == 0 && loaded->page == 0);
}

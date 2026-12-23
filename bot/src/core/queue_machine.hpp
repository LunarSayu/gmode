#pragma once

#include "queue_filter.hpp"

#include <algorithm>
#include <deque>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

// Decides what the auto-levels queue does next. It knows nothing about the game: level_queue.cpp carries out
// its commands and reports what happened. Times are seconds on the caller's clock.
namespace queue {
    // The server belongs to somebody else: one request at a time with a pause in between, longer after errors.
    inline constexpr double REQUEST_GAP = 6;
    inline constexpr double FIRST_BACKOFF = 10;
    inline constexpr double MAX_BACKOFF = 600;
    // Longer than the timeouts of the game's own HTTP client.
    inline constexpr double REPLY_TIMEOUT = 90;
    inline constexpr double OPEN_TIMEOUT = 120;
    inline constexpr double AUTO_PLAY_LIMIT = 15 * 60;
    inline constexpr int PAGE_SIZE = 10;
    // Downloads of one level without any reply, and requests that the server answered with "nothing".
    inline constexpr int MAX_TRIES = 3;
    inline constexpr int MAX_EMPTY = 2;
    // Without a single reply since the start the queue pauses after this many requests.
    inline constexpr int MAX_SILENT = 10;
    // Seconds the bot searches for a path in auto mode.
    inline constexpr int AUTO_SOLVE_LIMIT = 120;
    inline constexpr int MAX_DEATHS = 3;
    inline constexpr int MAX_UNCOUNTED = 3;
    inline constexpr size_t RECENT_SIZE = 20;

    struct Settings {
        Filter filter;
        int goal = 1000;
        // Solve mode only: seconds of search per level, and whether to collect the coins.
        int timeLimit = 300;
        bool coins = false;
    };

    struct Level {
        int id = 0;
        std::string name;
        bool completed = false;
        bool downloaded = false;
        // Set by the queue from the search that found the level.
        Plan plan = Plan::Solve;
    };

    struct Entry {
        int id = 0;
        std::string name;
        bool completed = false;
        // Why the level was skipped.
        std::string note;

        bool operator==(Entry const&) const = default;
    };

    enum class Status { Idle, Running, Paused, Finished };

    // Everything that survives a restart of the game.
    struct Save {
        Settings settings;
        Status status = Status::Idle;
        std::string message;
        int completed = 0;
        int stage = 0;
        int page = 0;
        std::set<int> skipped;
        // Newest first.
        std::deque<Entry> recent;
    };

    struct Command {
        enum class Type { None, Search, Download, Open, Solve, Leave };
        Type type = Type::None;
        // The level to download or open.
        int id = 0;
    };

    // What the game shows. `id` is the level's online id.
    struct Scene {
        enum class Type { Menu, Fade, Level, Editor };
        Type type = Type::Menu;
        int id = 0;
    };

    enum class Step { Leave, Choose, Search, Download, Ready, Open, Play };

    class Queue {
    public:
        explicit Queue(Save save = {}) : m_save(std::move(save)) {
            if (m_save.status == Status::Running) {
                m_save.status = Status::Paused;
                m_save.message = "Игра была закрыта. Нажми «Продолжить».";
            }
        }

        Save const& save() const { return m_save; }
        Step step() const { return m_step; }
        bool running() const { return m_save.status == Status::Running; }
        std::optional<Level> const& current() const { return m_current; }
        // The level on the screen that the queue has opened, 0 if there is none.
        int opened() const { return m_opened; }
        // The next level cannot be opened until the user leaves a level or the editor.
        bool blocked() const { return m_blocked; }
        // Seconds the bot may search for a path in the current level.
        int solveLimit() const {
            auto const& settings = m_save.settings;
            return settings.filter.mode == Mode::Solve ? settings.timeLimit : AUTO_SOLVE_LIMIT;
        }
        int failures() const { return m_failures; }
        double secondsToRequest() const { return std::max(0.0, m_requestAt - m_now); }

        // True once after anything in save() changed.
        bool takeChanged() { return std::exchange(m_changed, false); }

        // Starts counting from zero. Skipped levels stay skipped.
        void start(Settings settings) {
            m_save.completed = 0;
            m_save.recent.clear();
            m_current.reset();
            restartSearch();
            run(settings);
        }

        // Goes on after a pause; another filter starts its own search.
        void resume(Settings settings) {
            if (settings.filter != m_save.settings.filter) {
                restartSearch();
                m_current.reset();
            }
            run(settings);
        }

        // Keeps the current level: it still counts if it gets completed, and is played again otherwise.
        void pause(std::string message) {
            if (running()) {
                end(Status::Paused, std::move(message));
            }
        }

        void stop() {
            if (running() || m_save.status == Status::Paused) {
                end(Status::Idle, "Остановлено.");
            }
        }

        Command update(double now, Scene scene) {
            bool free = scene.type == Scene::Type::Menu;
            m_now = now;
            if (free) {
                m_opened = 0;
            }
            bool ours = scene.type == Scene::Type::Level && m_opened != 0 && scene.id == m_opened;
            m_blocked = !ours && (scene.type == Scene::Type::Level || scene.type == Scene::Type::Editor);
            if (m_waiting && now >= m_replyBy) {
                m_step == Step::Download ? downloadFailed(false) : searchFailed(false);
            }
            if (!running()) {
                return {};
            }
            if (m_step == Step::Leave) {
                if (!free) {
                    return {ours ? Command::Type::Leave : Command::Type::None};
                }
                m_step = Step::Choose;
            }
            if (m_step == Step::Choose) {
                if (auto command = choose(); command.type != Command::Type::None) {
                    return command;
                }
            }
            if (m_step == Step::Ready && free) {
                m_opened = m_current->id;
                m_step = Step::Open;
                m_stepUntil = now + OPEN_TIMEOUT;
                return {Command::Type::Open, m_current->id};
            }
            if (m_step == Step::Play && std::exchange(m_solveAsked, false)) {
                return {Command::Type::Solve, m_current->id};
            }
            if (m_step == Step::Open && now >= m_stepUntil) {
                levelFailed("Уровень не открылся.");
            } else if (m_step == Step::Play && now >= m_stepUntil) {
                levelFailed("Уровень идёт слишком долго.");
            }
            return {};
        }

        // `total` is how many levels match the search, -1 if the server did not say.
        void pageFound(std::vector<Level> const& levels, int total) {
            replied();
            if (m_step != Step::Search) {
                return;
            }
            m_step = Step::Choose;
            m_failures = 0;
            m_silent = 0;
            m_empty = 0;
            m_resumedPage = false;
            m_serverSeen = true;
            m_pageLoaded = true;
            m_pageCompleted = false;
            m_lastPage = total >= 0 ? (m_save.page + 1) * PAGE_SIZE >= total : levels.size() < PAGE_SIZE;
            auto plan = searchAt(m_save.settings.filter, m_save.stage).plan;
            for (auto const& level : levels) {
                if (!level.completed && !m_save.skipped.contains(level.id) && !m_notDownloaded.contains(level.id)) {
                    m_batch.push_back(level);
                    m_batch.back().plan = plan;
                }
            }
        }

        // `answered`: the server did reply, which means that it has nothing for this search.
        void searchFailed(bool answered) {
            requestFailed(answered);
            if (m_step != Step::Search) {
                return;
            }
            m_step = Step::Choose;
            if (!answered) {
                if (++m_silent >= MAX_SILENT && !m_serverSeen) {
                    end(Status::Paused, "Сервер не отвечает. Проверь интернет и нажми «Продолжить».");
                }
                return;
            }
            m_silent = 0;
            m_serverSeen = true;
            if (++m_empty < MAX_EMPTY) {
                return;
            }
            m_empty = 0;
            // A page saved long ago may lie behind the end by now.
            if (std::exchange(m_resumedPage, false)) {
                m_save.page = 0;
                m_changed = true;
            } else {
                nextStage();
            }
        }

        void downloaded(int id) {
            replied();
            m_failures = 0;
            if (m_current && m_current->id == id) {
                m_current->downloaded = true;
                if (m_step == Step::Download) {
                    m_step = Step::Ready;
                }
            }
        }

        void downloadFailed(bool answered) {
            requestFailed(answered);
            if (m_step != Step::Download) {
                return;
            }
            m_step = Step::Choose;
            if (++m_tries < (answered ? MAX_EMPTY : MAX_TRIES)) {
                return;
            }
            // Maybe the server's fault, so this is forgotten when the game restarts.
            m_notDownloaded.insert(m_current->id);
            record(false, "Не скачался.");
        }

        void levelStarted() {
            if (m_step == Step::Open) {
                m_step = Step::Play;
                m_stepUntil = m_now + AUTO_PLAY_LIMIT;
                if (m_current->plan == Plan::Solve) {
                    askSolver();
                }
            }
        }

        // Only matters while the level plays itself: the solver handles deaths on its own.
        void playerDied() {
            if (m_step != Step::Play || m_current->plan == Plan::Solve || ++m_deaths < MAX_DEATHS) {
                return;
            }
            if (m_current->plan == Plan::WatchThenSolve) {
                // Remembered in the level, so that after a pause the bot plays it right away.
                m_current->plan = Plan::Solve;
                askSolver();
            } else {
                levelFailed("Убивает игрока, сам себя не проходит.");
            }
        }

        // `counted`: the game added the level to its own list of completed ones.
        void levelCompleted(int id, bool counted) {
            if (!m_current || m_current->id != id) {
                return;
            }
            if (!counted) {
                levelFailed("Игра не засчитала прохождение.");
                if (++m_uncounted >= MAX_UNCOUNTED) {
                    m_uncounted = 0;
                    pause("Игра не засчитывает прохождения. Проверь, засчитывается ли уровень, если пройти его самому.");
                }
                return;
            }
            m_uncounted = 0;
            m_pageCompleted = true;
            ++m_save.completed;
            record(true, "");
            m_step = Step::Leave;
        }

        // The level itself is to blame: it is never tried again.
        void levelFailed(std::string reason) {
            if (!m_current) {
                return;
            }
            m_save.skipped.insert(m_current->id);
            record(false, std::move(reason));
            m_step = Step::Leave;
        }

    private:
        Save m_save;
        Step m_step = Step::Leave;
        bool m_changed = false;
        int m_opened = 0;
        bool m_blocked = false;
        double m_now = 0;
        // Levels of the loaded page still to be played.
        std::deque<Level> m_batch;
        std::optional<Level> m_current;
        std::set<int> m_notDownloaded;
        bool m_pageLoaded = false;
        bool m_pageCompleted = false;
        bool m_lastPage = false;
        // The page comes from the save, not from this run.
        bool m_resumedPage = false;
        bool m_serverSeen = false;
        // A request is on its way; it may outlive the step that sent it.
        bool m_waiting = false;
        double m_replyBy = 0;
        double m_requestAt = 0;
        double m_stepUntil = 0;
        bool m_solveAsked = false;
        // In a row: requests without a reply, searches without a reply, and empty replies for the current page.
        int m_failures = 0;
        int m_silent = 0;
        int m_empty = 0;
        int m_tries = 0;
        int m_deaths = 0;
        int m_uncounted = 0;

        void restartSearch() {
            m_save.stage = 0;
            m_save.page = 0;
            m_batch.clear();
            m_pageLoaded = false;
        }

        void run(Settings settings) {
            m_save.settings = settings;
            m_save.status = Status::Running;
            m_save.message.clear();
            m_step = Step::Leave;
            m_serverSeen = false;
            m_silent = 0;
            m_empty = 0;
            m_resumedPage = m_save.page > 0;
            m_deaths = 0;
            m_changed = true;
        }

        void end(Status status, std::string message) {
            m_save.status = status;
            m_save.message = std::move(message);
            m_step = Step::Leave;
            m_changed = true;
        }

        bool canRequest() const {
            return !m_waiting && m_now >= m_requestAt;
        }

        Command request(Step step, Command command) {
            m_step = step;
            m_waiting = true;
            m_replyBy = m_now + REPLY_TIMEOUT;
            return command;
        }

        void replied() {
            m_waiting = false;
            m_requestAt = m_now + REQUEST_GAP;
        }

        void askSolver() {
            m_solveAsked = true;
            // The solver has its own limit; the rest is for polishing and the playback.
            m_stepUntil = m_now + AUTO_PLAY_LIMIT + 4.0 * solveLimit();
        }

        void requestFailed(bool answered) {
            if (answered) {
                replied();
                m_failures = 0;
                return;
            }
            m_waiting = false;
            double backoff = FIRST_BACKOFF;
            for (int i = 0; i < m_failures && backoff < MAX_BACKOFF; ++i) {
                backoff *= 2;
            }
            ++m_failures;
            m_requestAt = m_now + std::min(backoff, MAX_BACKOFF);
        }

        Command choose() {
            if (m_save.completed >= m_save.settings.goal) {
                end(Status::Finished, "Цель достигнута!");
                return {};
            }
            if (!m_current && !m_batch.empty()) {
                m_current = std::move(m_batch.front());
                m_batch.pop_front();
                m_tries = 0;
                m_deaths = 0;
            }
            if (m_current) {
                if (m_current->downloaded) {
                    m_step = Step::Ready;
                } else if (canRequest()) {
                    return request(Step::Download, {Command::Type::Download, m_current->id});
                }
                return {};
            }
            if (m_pageLoaded) {
                leavePage();
            }
            if (running() && canRequest()) {
                return request(Step::Search, {Command::Type::Search});
            }
            return {};
        }

        // Completed levels drop out of a search for uncompleted ones and later levels move up into the same page,
        // so it is worth asking for again until it brings nothing new.
        void leavePage() {
            m_pageLoaded = false;
            if (m_lastPage) {
                nextStage();
            } else if (!m_pageCompleted || !searchAt(m_save.settings.filter, m_save.stage).uncompletedOnly) {
                ++m_save.page;
                m_changed = true;
            }
        }

        void nextStage() {
            m_save.page = 0;
            m_changed = true;
            if (++m_save.stage < stageCount(m_save.settings.filter)) {
                return;
            }
            m_save.stage = 0;
            end(Status::Finished, "Новые уровни по этому фильтру закончились.");
        }

        void record(bool completed, std::string note) {
            m_save.recent.push_front({m_current->id, m_current->name, completed, std::move(note)});
            if (m_save.recent.size() > RECENT_SIZE) {
                m_save.recent.pop_back();
            }
            m_current.reset();
            m_changed = true;
        }
    };
}

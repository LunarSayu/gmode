// Compares the plain search with the careful one on toy levels:
//   search_bench [seeds] [kind of level]...
// The search around the shared parts of core/classic_search.hpp follows solver/classic.cpp.
#include "toy_level.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unordered_map>

using namespace classic;

namespace {
    // What things cost in the game on Slaughterhouse, in seconds, and how long a search may take.
    constexpr double ATTEMPT_COST = 0.006;
    constexpr double TICK_COST = 0.0003;
    constexpr double CELL_COST = 0.001;
    constexpr double TIME_LIMIT = 480;
    constexpr std::array<double, 4> SWITCH_CHANCES{0.01, 0.03, 0.1, 0.3};

    struct Cell {
        int node;
        toy::Player player;
        bool fine;
        int visits = 0;
        bool kept = true;
    };

    struct Result {
        bool solved = false;
        double seconds = 0;
        double reached = 0;
        double attempts = 0;
        double ticks = 0;
        double cells = 0;
        double mostKept = 0;
    };

    class Search {
    public:
        Search(std::vector<toy::Slice> const& level, uint64_t seed, bool mayBeCareful)
            : level(level), random(seed), mayBeCareful(mayBeCareful) {}

        Result run() {
            Result result;
            while (!result.solved && seconds() < TIME_LIMIT) {
                result.solved = attempt();
            }
            result.seconds = seconds();
            result.reached = static_cast<double>(furthest * 2) / static_cast<double>(level.size());
            result.attempts = attempts;
            result.ticks = static_cast<double>(ticks);
            result.cells = static_cast<double>(cells.size());
            result.mostKept = static_cast<double>(mostKept);
            return result;
        }

    private:
        std::vector<toy::Slice> const& level;
        Random random;
        bool mayBeCareful;
        std::vector<Node> nodes;
        std::unordered_map<uint64_t, Cell> cells;
        size_t furthest = 0;
        size_t forgottenAt = 0;
        size_t kept = 0;
        size_t mostKept = 0;
        size_t fineKept = 0;
        int attempts = 0;
        int advancedAt = 0;
        uint64_t ticks = 0;
        Stall stall;
        DeepRuns deepRuns;

        double seconds() const {
            return attempts * ATTEMPT_COST + static_cast<double>(ticks) * TICK_COST +
                static_cast<double>(cells.size()) * CELL_COST;
        }

        bool chance(double p) {
            return std::bernoulli_distribution(p)(random);
        }

        Cell& pick() {
            std::vector<Cell*> options;
            std::vector<double> weights;
            for (auto& [key, cell] : cells) {
                if (cell.kept) {
                    options.push_back(&cell);
                    weights.push_back(weight(cell));
                }
            }
            return *options[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)];
        }

        void drop(Cell& cell) {
            cell.kept = false;
            --kept;
            fineKept -= cell.fine;
        }

        double weight(Cell const& cell) const {
            return pickWeight(static_cast<double>(furthest - nodes[cell.node].decision), cell.visits);
        }

        void forgetFine() {
            std::vector<Cell*> fine;
            for (auto& [key, cell] : cells) {
                if (cell.kept && cell.fine) {
                    if (nodes[cell.node].decision + FINE_KEEP < furthest) {
                        drop(cell);
                    } else {
                        fine.push_back(&cell);
                    }
                }
            }
            if (fine.size() >= FINE_LIMIT) {
                auto half = fine.begin() + static_cast<ptrdiff_t>(fine.size() / 2);
                std::ranges::nth_element(fine, half, {}, [&](Cell const* cell) { return weight(*cell); });
                std::for_each(fine.begin(), half, [&](Cell* cell) { drop(*cell); });
            }
        }

        static Flight flight(toy::Player const& player) {
            switch (player.mode) {
                case toy::Mode::Ship:
                case toy::Mode::Wave:
                    return {player.y, Control::Hold, player.flipped};
                case toy::Mode::Ufo:
                case toy::Mode::Swing:
                    return {player.y, Control::Tap, player.flipped};
                default:
                    return {player.y, Control::None, player.flipped};
            }
        }

        // Returns whether the level was beaten.
        bool attempt() {
            toy::Player player;
            int parent = -1;
            size_t base = 0;
            std::optional<Retry> retry;
            std::optional<Steering> steering;
            bool careful = mayBeCareful && stall.careful(attempts - advancedAt, furthest);
            ++attempts;
            if (!cells.empty()) {
                if (careful && chance(RETRY_CHANCE)) {
                    retry = deepRuns.retry(nodes, [&](int node) { return cells.at(nodes[node].cell).kept; }, attempts, random);
                }
                auto& cell = retry ? cells.at(nodes[retry->node].cell) : pick();
                ++cell.visits;
                player = cell.player;
                parent = cell.node;
                base = nodes[parent].decision;
                if (retry ? retry->way == Way::Steer : careful && chance(STEER_CHANCE)) {
                    steering.emplace(player.y, random);
                }
            }
            std::uniform_int_distribution<size_t> option(0, SWITCH_CHANCES.size() - 1);
            double pressChance = SWITCH_CHANCES[option(random)];
            double releaseChance = SWITCH_CHANCES[option(random)];

            buttons::Mask want = player.held;
            std::vector<macro::Input> inputs;
            size_t nextInput = 0;
            size_t idle = 0;
            for (size_t tick = base * 2;; ++tick) {
                if (tick == level.size()) {
                    return true;
                }
                auto frame = static_cast<unsigned>(tick * 2);
                if (tick % 2 == 0) {
                    size_t k = tick / 2;
                    if (k > base) {
                        bool fine = false;
                        uint64_t key = 0;
                        mix(key, static_cast<int64_t>(k / CELL_DECISIONS));
                        mix(key, player.held);
                        mixBody(key, static_cast<float>(player.y), player.velocity,
                            static_cast<int>(player.mode) * 2 + player.flipped);
                        if (careful && flight(player).control != Control::None && k + FINE_STRETCH > furthest && cells.contains(key)) {
                            mixFine(key, static_cast<float>(player.y), player.velocity);
                            fine = true;
                        }
                        if (!cells.contains(key)) {
                            nodes.push_back({parent, k, frame, key, std::move(inputs)});
                            inputs.clear();
                            parent = static_cast<int>(nodes.size() - 1);
                            base = k;
                            idle = 0;
                            cells.emplace(key, Cell{parent, player, fine});
                            fineKept += fine;
                            mostKept = std::max(mostKept, ++kept);
                            if (k > furthest) {
                                furthest = k;
                                advancedAt = attempts;
                            }
                            if (fineKept >= FINE_LIMIT || (fineKept > 0 && k >= forgottenAt + FINE_FORGET_STEP)) {
                                forgottenAt = k;
                                forgetFine();
                            }
                        } else if ((!retry || k > retry->end) && ++idle > IDLE_LIMIT) {
                            return false;
                        }
                    }
                    if (retry && frame < retry->until) {
                        for (; nextInput < retry->script.size() && retry->script[nextInput].frame <= frame; ++nextInput) {
                            want = macro::applyInput(want, retry->script[nextInput]);
                        }
                    } else if (auto now = flight(player); steering && now.control != Control::None) {
                        want = steering->hold(now, want, random);
                    } else if (chance(want ? releaseChance : pressChance)) {
                        want ^= buttons::JUMP;
                    }
                    if (want != player.held) {
                        macro::appendChanges(inputs, frame, player.held, want);
                        player.press(want);
                    }
                }
                player.enter(level[tick].mode);
                player.step(level[tick].floor, level[tick].ceiling);
                ++ticks;
                if (level[tick].kills(player.y)) {
                    deepRuns.add(parent, tick / 2, 0, std::move(inputs), attempts);
                    return false;
                }
            }
        }
    };

    struct Job {
        toy::Kind const& kind;
        uint64_t seed;
        std::array<Result, 2> results{};
    };

    void print(char const* name, std::vector<Job> const& jobs, toy::Kind const* kind, size_t strategy) {
        Result sum;
        int solved = 0;
        int count = 0;
        for (auto const& job : jobs) {
            if (kind && &job.kind != kind) {
                continue;
            }
            auto const& result = job.results[strategy];
            ++count;
            solved += result.solved;
            sum.seconds += result.seconds;
            sum.reached += result.reached;
            sum.attempts += result.attempts;
            sum.ticks += result.ticks;
            sum.cells += result.cells;
            sum.mostKept = std::max(sum.mostKept, result.mostKept);
        }
        std::printf("%-16s %-7s beaten %2d/%2d  reached %3.0f%%  %5.0f s  %6.0f attempts  %8.0f ticks  %6.0f cells, %5.0f kept\n", name,
            strategy ? "careful" : "plain", solved, count, 100 * sum.reached / count, sum.seconds / count, sum.attempts / count,
            sum.ticks / count, sum.cells / count, sum.mostKept);
    }
}

int main(int argc, char** argv) {
    int seeds = argc > 1 ? std::atoi(argv[1]) : 8;
    std::vector<Job> jobs;
    for (auto const& kind : toy::kinds()) {
        if (argc > 2 && std::find(argv + 2, argv + argc, kind.name) == argv + argc) {
            continue;
        }
        for (int seed = 1; seed <= seeds; ++seed) {
            jobs.push_back({kind, static_cast<uint64_t>(seed)});
        }
    }
    std::atomic<size_t> next = 0;
    std::vector<std::jthread> workers;
    for (unsigned i = 0; i < std::max(std::thread::hardware_concurrency(), 1u); ++i) {
        workers.emplace_back([&] {
            for (size_t at = next++; at < jobs.size() * 2; at = next++) {
                auto& job = jobs[at / 2];
                auto level = toy::build(job.kind, job.seed);
                job.results[at % 2] = Search(level, job.seed, at % 2 == 1).run();
            }
        });
    }
    workers.clear();
    for (size_t i = 0; i < jobs.size(); i += seeds) {
        print(jobs[i].kind.name.c_str(), jobs, &jobs[i].kind, 0);
        print("", jobs, &jobs[i].kind, 1);
    }
    print("all", jobs, nullptr, 0);
    print("", jobs, nullptr, 1);
}

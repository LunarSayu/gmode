#pragma once

#include "input.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

// The game-free part of the search in levels that scroll by themselves: which states are the same cell, how
// likely a cell is picked, and what the search does differently once the front stops moving.
namespace classic {
    using Random = std::mt19937_64;

    // Held buttons may change every DECISION units of m_currentProgress (two physics ticks).
    inline constexpr unsigned DECISION = 4;
    inline constexpr size_t CELL_DECISIONS = 8;
    inline constexpr float CELL_HEIGHT = 15;
    inline constexpr double RISING = 1;
    // An exploration that finds no new cell for this many decisions is abandoned.
    inline constexpr size_t IDLE_LIMIT = 60;
    // A cell this many decisions behind the furthest one is e times less likely to be picked.
    inline constexpr double PICK_FALLOFF = 60;

    // The front stands still after PATIENCE attempts without getting further. The search then stays careful until
    // it is CAREFUL_STRETCH decisions past that spot: a narrow passage rarely comes alone.
    inline constexpr int PATIENCE = 200;
    inline constexpr size_t CAREFUL_STRETCH = 240;
    // This near the front a careful search tells more states of a flying player apart. A narrow gap lets only some
    // heights and speeds through, and a cell keeps the first state that came, which is often doomed.
    inline constexpr size_t FINE_STRETCH = 120;
    inline constexpr float FINE_HEIGHT = 7.5f;
    inline constexpr double FINE_VELOCITY = 3;
    // They are many, so their states are let go this far behind the front, even on the way there. Checked every FORGET_STEP decisions.
    inline constexpr size_t FINE_KEEP = 300;
    inline constexpr size_t FINE_FORGET_STEP = 60;
    // Each holds a checkpoint of up to half a megabyte. Past this many the half least likely to be picked goes.
    inline constexpr size_t FINE_LIMIT = 1000;
    // Careful attempts that try a deep run again, and those of the others that steer.
    inline constexpr double RETRY_CHANCE = 0.3;
    inline constexpr double STEER_CHANCE = 0.5;

    inline void mix(uint64_t& hash, int64_t value) {
        hash = (hash ^ static_cast<uint64_t>(value)) * 0x9e3779b97f4a7c15;
        hash ^= hash >> 29;
    }

    // A reached state and the inputs from its parent (or the level start) up to it.
    struct Node {
        int parent;
        size_t decision;
        unsigned frame;
        uint64_t cell;
        std::vector<macro::Input> inputs;
    };

    // The nodes from the level start to `node`.
    inline std::vector<int> chain(std::vector<Node> const& nodes, int node) {
        std::vector<int> path;
        for (; node >= 0; node = nodes[node].parent) {
            path.push_back(node);
        }
        std::ranges::reverse(path);
        return path;
    }

    // The inputs from the level start up to the state of `node`.
    inline std::vector<macro::Input> inputsTo(std::vector<Node> const& nodes, int node) {
        std::vector<macro::Input> inputs;
        for (int n : chain(nodes, node)) {
            inputs.insert(inputs.end(), nodes[n].inputs.begin(), nodes[n].inputs.end());
        }
        return inputs;
    }

    inline void mixBody(uint64_t& key, float y, double velocity, int kind) {
        mix(key, static_cast<int64_t>(std::floor(y / CELL_HEIGHT)));
        mix(key, kind);
        // Rising and falling at the same height lead to different places: a jump over a spike to an orb
        // needs the rising one, and the cell keeps whichever came first.
        mix(key, (velocity > RISING) - (velocity < -RISING));
    }

    inline void mixFine(uint64_t& key, float y, double velocity) {
        mix(key, static_cast<int64_t>(std::floor(y / FINE_HEIGHT)));
        mix(key, static_cast<int64_t>(std::floor(velocity / FINE_VELOCITY)));
    }

    // Prefers cells near the front, and fresh over ones that keep dying.
    inline double pickWeight(double behind, int visits) {
        return std::exp(-behind / PICK_FALLOFF) / (1 + visits);
    }

    // The nodes in play and those on the way to them.
    inline std::vector<bool> withAncestors(std::vector<Node> const& nodes, std::vector<int> const& inPlay) {
        std::vector<bool> keep(nodes.size());
        for (int node : inPlay) {
            for (; node >= 0 && !keep[node]; node = nodes[node].parent) {
                keep[node] = true;
            }
        }
        return keep;
    }

    // When memory runs short one cell in so many decisions stays along every way, for deep runs to be retried from.
    inline constexpr size_t MILESTONE_STEP = 50;

    inline bool isMilestone(std::vector<Node> const& nodes, int node) {
        int parent = nodes[node].parent;
        return parent < 0 || nodes[node].decision / MILESTONE_STEP != nodes[parent].decision / MILESTONE_STEP;
    }

    // Whether the front stands still.
    class Stall {
    public:
        // Asked before each attempt with the attempts since the front last moved.
        bool careful(int standing, size_t front) {
            if (front >= until && standing > PATIENCE) {
                until = front + CAREFUL_STRETCH;
            }
            return front < until;
        }

    private:
        size_t until = 0;
    };

    // What holding the button does to the height: carries the player against gravity (ship, wave), or acts once
    // per press (UFO, swing). The other modes cannot be steered to a height.
    enum class Control { None, Hold, Tap };

    struct Flight {
        double y = 0;
        Control control = Control::None;
        bool upsideDown = false;
    };

    // Flies to random heights. Random presses hardly ever keep a straight line or hit a small gap.
    class Steering {
    public:
        Steering(double y, Random& random) : lastY(y), target(y) {
            constexpr std::array<double, 4> SPREADS{2, 8, 25, 80};
            constexpr std::array<double, 5> LEADS{0, 3, 6, 12, 24};
            constexpr std::array<double, 3> CHANCES{0.01, 0.03, 0.1};
            spread = oneOf(SPREADS, random);
            lead = oneOf(LEADS, random);
            retargetChance = oneOf(CHANCES, random);
            retarget(y, random);
        }

        // The button for the next decision.
        bool hold(Flight const& flight, bool held, Random& random) {
            double rate = flight.y - lastY;
            lastY = flight.y;
            if (std::bernoulli_distribution(retargetChance)(random)) {
                retarget(flight.y, random);
            }
            bool up = flight.y + rate * lead < target;
            bool push = up != flight.upsideDown;
            return flight.control == Control::Hold ? push : push && !held;
        }

    private:
        template <size_t N>
        static double oneOf(std::array<double, N> const& values, Random& random) {
            return values[std::uniform_int_distribution<size_t>(0, N - 1)(random)];
        }

        void retarget(double y, Random& random) {
            target = std::normal_distribution<double>(y, spread)(random);
        }

        double lastY;
        double target;
        // How far new targets lie, how many decisions ahead the height is foreseen, how often the target changes.
        double spread = 0;
        double lead = 0;
        double retargetChance = 0;
    };

    // How a run goes on after its script.
    enum class Way { Random, Steer, Vary };
    inline constexpr std::array<char const*, 3> WAY_NAMES{"random", "steered", "varied"};

    // A deep run to try again: from the state of `node`, press `script` up to frame `until`, then go on by `way`.
    struct Retry {
        int node = -1;
        std::vector<macro::Input> script{};
        unsigned until = 0;
        // Where the first try died. Up to there new cells are not to be expected.
        size_t end = 0;
        Way way = Way::Random;
    };

    // The runs that died furthest. Cells lie several decisions apart and hold one state each, so the run that nearly
    // made it is lost with them; its inputs are kept instead, which costs no checkpoint.
    class DeepRuns {
    public:
        // `inputs` lead from the state of `node` to the death at decision `end`. More coins beat a longer way.
        void add(int node, size_t end, int coins, std::vector<macro::Input> inputs, int attempt) {
            if (coins < mostCoins || (coins == mostCoins && end + WINDOW < deepest)) {
                return;
            }
            if (coins > mostCoins) {
                mostCoins = coins;
                deepest = 0;
                runs.clear();
            }
            if (end > deepest) {
                deepest = end;
                deepenedAt = attempt;
                std::erase_if(runs, [&](Run const& run) { return run.end + WINDOW < deepest; });
            }
            Run added{node, end, std::move(inputs)};
            if (runs.size() == CAPACITY) {
                auto worst = std::ranges::min_element(runs, {}, [&](Run const& run) { return weight(run); });
                if (weight(*worst) > weight(added)) {
                    return;
                }
                runs.erase(worst);
            }
            runs.push_back(std::move(added));
        }

        // Goes back a random way from a death and tries something else there. `usable` tells whether a run can start
        // in the state of a node.
        std::optional<Retry> retry(std::vector<Node> const& nodes, auto&& usable, int attempt, Random& random) {
            if (runs.empty()) {
                return std::nullopt;
            }
            std::vector<double> weights;
            for (auto const& run : runs) {
                weights.push_back(weight(run));
            }
            auto& run = runs[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)];
            ++run.tries;
            Retry result{.end = run.end};
            result.way = static_cast<Way>(std::uniform_int_distribution<int>(0, 2)(random));
            // Most mistakes are made shortly before the death; the longer nothing helps, the further back it goes.
            double most = BACK * (1 + (attempt - deepenedAt) / BACK_GROWTH);
            auto back = static_cast<size_t>(std::exp(std::uniform_real_distribution<double>(0, std::log(most))(random)));
            size_t from = run.end - std::min(back, run.end);

            std::vector<int> path;
            int node = run.node;
            for (; node >= 0 && (nodes[node].decision > from || !usable(node)); node = nodes[node].parent) {
                path.push_back(node);
            }
            if (node < 0) {
                return std::nullopt;
            }
            result.node = node;
            for (auto at = path.rbegin(); at != path.rend(); ++at) {
                result.script.insert(result.script.end(), nodes[*at].inputs.begin(), nodes[*at].inputs.end());
            }
            result.script.insert(result.script.end(), run.inputs.begin(), run.inputs.end());
            result.until = static_cast<unsigned>(from) * DECISION;
            if (result.way == Way::Vary) {
                vary(result.script, result.until, random);
                result.until = static_cast<unsigned>(run.end) * DECISION;
            }
            return result;
        }

        size_t deepestDecision() const {
            return deepest;
        }

        size_t size() const {
            return runs.size();
        }

    private:
        struct Run {
            int node;
            size_t end;
            std::vector<macro::Input> inputs;
            int tries = 0;
        };

        // Runs that died this many decisions before the deepest one are dropped; FALLOFF decisions less make
        // a run e times less likely.
        static constexpr size_t WINDOW = 12;
        static constexpr double FALLOFF = 4;
        static constexpr size_t CAPACITY = 64;
        static constexpr double BACK = 64;
        static constexpr double BACK_GROWTH = 1000;

        double weight(Run const& run) const {
            return std::exp(-static_cast<double>(deepest - run.end) / FALLOFF) / (1 + run.tries);
        }

        // Moves one of the inputs from `frame` on by a few decisions, or adds a short press or release at `frame`.
        static void vary(std::vector<macro::Input>& script, unsigned frame, Random& random) {
            auto first = std::ranges::lower_bound(script, frame, {}, &macro::Input::frame);
            auto left = script.end() - first;
            if (left > 0 && std::bernoulli_distribution(2.0 / 3)(random)) {
                auto moved = first + std::uniform_int_distribution<ptrdiff_t>(0, left - 1)(random);
                int64_t by = std::uniform_int_distribution<int>(1, 4)(random) * static_cast<int>(DECISION);
                if (std::bernoulli_distribution(0.5)(random)) {
                    by = -by;
                }
                // Never past its neighbours, or presses and releases would change places.
                int64_t least = moved == script.begin() ? frame : std::max(frame, std::prev(moved)->frame);
                int64_t most = std::next(moved) == script.end() ? INT32_MAX : std::next(moved)->frame;
                moved->frame = static_cast<uint32_t>(std::clamp(moved->frame + by, least, most));
                return;
            }
            bool held = first != script.begin() && std::prev(first)->down;
            unsigned length = std::uniform_int_distribution<unsigned>(1, 8)(random) * DECISION;
            // What the run did meanwhile gives way to the new press.
            auto last = std::ranges::upper_bound(first, script.end(), frame + length, {}, &macro::Input::frame);
            bool after = last == first ? held : std::prev(last)->down;
            std::vector<macro::Input> added{{.frame = frame, .down = !held}};
            if (after == held) {
                added.push_back({.frame = frame + length, .down = held});
            }
            script.insert(script.erase(first, last), added.begin(), added.end());
        }

        std::vector<Run> runs;
        int mostCoins = 0;
        size_t deepest = 0;
        int deepenedAt = 0;
    };
}

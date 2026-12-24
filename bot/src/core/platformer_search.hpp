#pragma once

#include "buttons.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The game-free part of the platformer search: what counts as a new state, which one to explore
// next, which to forget, and how the random buttons change.
namespace platformer {
    // States closer than this are the same cell; cells are picked by sector first, so that every
    // part of the level gets explored however many cells it holds. Each cell costs a checkpoint, so
    // they are no finer than finding the way needs.
    inline constexpr float CELL_WIDTH = 40;
    inline constexpr float CELL_HEIGHT = 30;
    inline constexpr float SECTOR = 160;
    // Slower than this counts as standing still.
    inline constexpr double MOVING = 0.5;
    // Most picks favor sectors near the finish: this much farther is e times less likely.
    inline constexpr double GREEDY = 0.8;
    inline constexpr double GOAL_SCALE = 500;
    // Sectors short of the latest level checkpoint are this much less likely.
    inline constexpr double STAGE_FALLOFF = 20;
    // The distance may be misleading: the longer nothing gets nearer, the fewer picks follow it, halved after
    // this many attempts. By then the search counts as stuck: the latest level checkpoint may be a side path.
    inline constexpr int STUCK_PATIENCE = 400;
    inline constexpr double MIN_GREEDY = 0.1;
    // Once stuck, ways that have operated less of the level are this much less likely, per thing.
    inline constexpr double OPERATED_FALLOFF = 3;
    // A cell in the air is picked this much less often than one where the player stands.
    inline constexpr double AIRBORNE = 0.35;
    // Among the cells of a sector those reached sooner are preferred, so that the found path stays short:
    // this many decisions on top of both times keep early cells from differing much.
    inline constexpr double COST_SLACK = 600;
    // Solids and hazards this near a cell are part of it, told apart once moved this far: a door halfway
    // open is not the closed one, and waiting for it has to lead to new cells.
    inline constexpr float NEAR_X = 150;
    inline constexpr float NEAR_Y = 120;
    inline constexpr float MOVE_STEP = 15;
    // Things that move for ever would make every visit of a place a new one: it keeps at most this many
    // cells, which is enough for the steps of a door.
    inline constexpr int STATES_PER_PLACE = 8;
    // A run that waits starts in a cell where the player stands and something is still to happen in the
    // level; one that only stands is picked this much less often, in case the level gives no such sign.
    inline constexpr double NO_SIGN_WAIT = 0.02;

    struct Motion {
        float x = 0;
        float y = 0;
        double xVelocity = 0;
        double yVelocity = 0;
        int kind = 0;  // game mode, size and gravity
    };

    // What separates states besides where the players are.
    struct Progress {
        uint64_t items = 0;
        int coins = 0;
        int stage = 0;  // level checkpoints touched
        int waited = 0;  // how long a waiting run has stood here, in steps; 0 for other runs
        uint64_t operated = 0;  // which touch triggers have been set off or switched, see addOperated
        // How many of those there are, and the sum of the item counters.
        int switched = 0;
        uint64_t collected = 0;
    };

    inline void mix(uint64_t& hash, int64_t value) {
        hash = (hash ^ static_cast<uint64_t>(value)) * 0x9e3779b97f4a7c15;
        hash ^= hash >> 29;
    }

    inline int direction(double velocity) {
        return (velocity > MOVING) - (velocity < -MOVING);
    }

    inline int64_t step(float position, float size) {
        return static_cast<int64_t>(std::floor(position / size));
    }

    // Adds trigger `index` to the set of the operated ones. The order does not matter.
    inline void addOperated(uint64_t& operated, size_t index) {
        uint64_t hash = 0;
        mix(hash, static_cast<int64_t>(index) + 1);
        operated += hash;
    }

    inline void mixProgress(uint64_t& hash, Progress const& progress) {
        mix(hash, static_cast<int64_t>(progress.operated));
        mix(hash, static_cast<int64_t>(progress.items));
        mix(hash, progress.coins);
        mix(hash, progress.stage);
    }

    // A solid or hazard that triggers can move or switch off.
    struct Movable {
        float x = 0;
        float y = 0;
        float startX = 0;
        float startY = 0;
        bool disabled = false;
    };

    // Adds object `index` to the state of the level around the player's cell, unless it is away from there
    // or where the level put it. The order of the calls does not matter.
    inline void addState(uint64_t& state, size_t index, Movable const& object, Motion const& player) {
        float x = (step(player.x, CELL_WIDTH) + 0.5f) * CELL_WIDTH;
        float y = (step(player.y, CELL_HEIGHT) + 0.5f) * CELL_HEIGHT;
        if (std::abs(object.x - x) > NEAR_X || std::abs(object.y - y) > NEAR_Y) {
            return;
        }
        auto moveX = static_cast<int64_t>(std::round((object.x - object.startX) / MOVE_STEP));
        auto moveY = static_cast<int64_t>(std::round((object.y - object.startY) / MOVE_STEP));
        if (moveX == 0 && moveY == 0 && !object.disabled) {
            return;
        }
        uint64_t hash = 0;
        mix(hash, static_cast<int64_t>(index) + 1);
        mix(hash, moveX);
        mix(hash, moveY);
        mix(hash, object.disabled);
        state += hash;
    }

    // Where the player is, however they move there: only a new spot shows that a run still explores.
    inline uint64_t spotKey(Motion const& p, Progress const& progress) {
        uint64_t key = 0;
        mix(key, step(p.x, CELL_WIDTH));
        mix(key, step(p.y, CELL_HEIGHT));
        mix(key, p.kind);
        mix(key, progress.waited);
        mixProgress(key, progress);
        return key;
    }

    // `level` is the state gathered by addState.
    inline uint64_t cellKey(std::span<Motion const> players, buttons::Mask held, Progress const& progress,
        uint64_t level = 0) {
        uint64_t key = 0;
        mix(key, static_cast<int64_t>(level));
        for (auto const& p : players) {
            mix(key, step(p.x, CELL_WIDTH));
            mix(key, step(p.y, CELL_HEIGHT));
            mix(key, direction(p.xVelocity));
            mix(key, direction(p.yVelocity));
            mix(key, p.kind);
        }
        // Where the walk keys stand shows in the velocity; a held jump acts later, on orbs.
        mix(key, held & buttons::JUMP);
        // Not part of the sector: waiting on leads to a new cell, not to a new part of the level.
        mix(key, progress.waited);
        mixProgress(key, progress);
        return key;
    }

    // Sectors only count the switches and tell the item counters apart by their size: every combination of
    // the exact ones would be a part of the level of its own, thousands of them where there are many.
    inline uint64_t sectorKey(Motion const& p, Progress const& progress) {
        uint64_t key = 0;
        mix(key, step(p.x, SECTOR));
        mix(key, step(p.y, SECTOR));
        mix(key, progress.coins);
        mix(key, progress.stage);
        mix(key, progress.switched);
        mix(key, std::bit_width(progress.collected));
        return key;
    }

    struct Chances {
        double press = 0;    // jump, per decision
        double release = 0;
        double turn = 0;     // changing between left, right and standing
    };

    // Never holds left and right at once.
    inline buttons::Mask nextHeld(buttons::Mask held, Chances const& chances, std::mt19937_64& random) {
        if (std::bernoulli_distribution(held & buttons::JUMP ? chances.release : chances.press)(random)) {
            held ^= buttons::JUMP;
        }
        if (std::bernoulli_distribution(chances.turn)(random)) {
            constexpr buttons::Mask DIRECTIONS[]{0, buttons::LEFT, buttons::RIGHT};
            double weights[3];
            for (int i = 0; i < 3; ++i) {
                bool current = (held & (buttons::LEFT | buttons::RIGHT)) == DIRECTIONS[i];
                // Standing still explores little: it is picked a quarter as often as walking.
                weights[i] = current ? 0 : DIRECTIONS[i] ? 4 : 1;
            }
            std::discrete_distribution<int> distribution(std::begin(weights), std::end(weights));
            held = static_cast<buttons::Mask>((held & ~(buttons::LEFT | buttons::RIGHT)) | DIRECTIONS[distribution(random)]);
        }
        return held;
    }

    // What makes a cell a place to wait in.
    struct Waiting {
        bool standing = false;
        bool pending = false;  // delayed spawns or moves are still under way
        int waited = 0;
    };

    // Things by where they are, to look only at those near the player: big levels have tens of thousands.
    class Grid {
    public:
        static constexpr float SIZE = 200;

        void clear() {
            for (auto& [key, ids] : m_buckets) {
                ids.clear();
            }
        }

        void add(uint32_t id, float x, float y) {
            m_buckets[bucket(step(x, SIZE), step(y, SIZE))].push_back(id);
        }

        // Visits everything added within `dx` and `dy` of the point, and some a little farther off.
        template <class F>
        void around(float x, float y, float dx, float dy, F&& visit) const {
            for (auto column = step(x - dx, SIZE); column <= step(x + dx, SIZE); ++column) {
                for (auto row = step(y - dy, SIZE); row <= step(y + dy, SIZE); ++row) {
                    if (auto it = m_buckets.find(bucket(column, row)); it != m_buckets.end()) {
                        for (auto id : it->second) {
                            visit(id);
                        }
                    }
                }
            }
        }

    private:
        static uint64_t bucket(int64_t column, int64_t row) {
            return (static_cast<uint64_t>(column) << 32) ^ static_cast<uint32_t>(row);
        }

        std::unordered_map<uint64_t, std::vector<uint32_t>> m_buckets;
    };

    // Runs made of whole moves: walk one way for a while, jump holding anything from a tap to the full
    // jump, steer as a choice of its own. Independent coin flips every decision rarely line these up.
    struct Moves {
        // Decisions until the walk keys change, until the jump is pressed and until it is let go.
        int walk = 0;
        int wait = 0;
        int hold = 0;

        // Short and long spans alike: every doubling is as likely as any other.
        static int span(int low, int high, std::mt19937_64& random) {
            std::uniform_real_distribution<double> power(std::log(low), std::log(high));
            return static_cast<int>(std::lround(std::exp(power(random))));
        }

        // `toward` is the walk key that leads to the finish, if the run is to lean that way.
        buttons::Mask next(buttons::Mask held, std::mt19937_64& random, buttons::Mask toward = 0) {
            if (--walk <= 0) {
                constexpr buttons::Mask DIRECTIONS[]{0, buttons::LEFT, buttons::RIGHT};
                std::discrete_distribution<int> direction{
                    1, toward == buttons::LEFT ? 16.0 : 4.0, toward == buttons::RIGHT ? 16.0 : 4.0};
                held = static_cast<buttons::Mask>((held & ~(buttons::LEFT | buttons::RIGHT)) | DIRECTIONS[direction(random)]);
                walk = span(4, 160, random);
            }
            if (held & buttons::JUMP) {
                if (--hold <= 0) {
                    held &= ~buttons::JUMP;
                    wait = span(1, 120, random);
                }
            } else if (--wait <= 0) {
                held |= buttons::JUMP;
                // Half of the jumps are held long enough for the highest.
                hold = std::bernoulli_distribution(0.5)(random) ? span(40, 80, random) : span(1, 40, random);
            }
            return held;
        }
    };

    // A ride on something that moves: the player is carried while no walk key is held, and random moves soon
    // walk off it. Most runs that get onto one hold still instead, jumping and stepping now and then, until
    // they get off at a random moment.
    class Ride {
    public:
        static constexpr double CHANCE = 0.8;
        static constexpr double LEAVE = 1.0 / 600;  // per decision: 5 s on average
        static constexpr int GRACE = 120;  // decisions off it that a jump may take
        static constexpr int LIMIT = 4800;

        // `carried`: the player stands on something that has just moved. The buttons to hold, if riding.
        std::optional<buttons::Mask> next(bool carried, std::mt19937_64& random) {
            if (carried) {
                if (!m_on) {
                    m_on = true;
                    m_left = std::bernoulli_distribution(CHANCE)(random) ? LIMIT : 0;
                    m_held = 0;
                }
                m_away = 0;
            } else if (m_on && ++m_away > GRACE) {
                m_on = false;
                m_left = 0;
            }
            if (m_left == 0 || std::bernoulli_distribution(LEAVE)(random)) {
                m_left = 0;
                return std::nullopt;
            }
            --m_left;
            constexpr buttons::Mask WALK = buttons::LEFT | buttons::RIGHT;
            if (m_step > 0 && --m_step == 0) {
                m_held &= ~WALK;
            }
            if (m_held & buttons::JUMP) {
                if (--m_hold <= 0) {
                    m_held &= ~buttons::JUMP;
                }
            } else if (std::bernoulli_distribution(1.0 / 180)(random)) {
                // A jump goes straight up or to a side, for as long as it is held and a little more.
                m_held = buttons::JUMP | side(random);
                m_hold = Moves::span(1, 60, random);
                m_step = m_hold + Moves::span(1, 30, random);
            } else if (!(m_held & WALK) && std::bernoulli_distribution(1.0 / 180)(random)) {
                m_held |= side(random);
                m_step = Moves::span(1, 12, random);
            }
            return m_held;
        }

    private:
        static buttons::Mask side(std::mt19937_64& random) {
            constexpr buttons::Mask SIDES[]{0, buttons::LEFT, buttons::RIGHT};
            return SIDES[std::uniform_int_distribution<int>(0, 2)(random)];
        }

        bool m_on = false;
        int m_away = 0;
        int m_left = 0;
        int m_step = 0;
        int m_hold = 0;
        buttons::Mask m_held = 0;
    };

    // Bookkeeping of the reached cells. The caller keeps what is needed to return to them.
    class Archive {
    public:
        // A cell worth storing: reached in clearly fewer decisions than before, or not seen yet and at a
        // place that has room. The place is the cell whatever the state of the level around it.
        bool wants(uint64_t key, uint64_t place, size_t cost) const {
            auto it = m_cells.find(key);
            if (it != m_cells.end()) {
                return cost + std::max<size_t>(120, it->second.cost / 5) < it->second.cost;
            }
            auto states = m_places.find(place);
            return states == m_places.end() || states->second < STATES_PER_PLACE;
        }

        // `distance` is to the finish. Replacing a cell keeps its place and its visits.
        void put(uint64_t key, uint64_t place, uint64_t sector, size_t cost, float distance, int stage,
            Waiting waiting = {}, int operated = 0, std::pair<int, int> square = {}) {
            auto [cell, added] = m_cells.try_emplace(key, Cell{sector, cost});
            cell->second.cost = cost;
            cell->second.waiting = waiting;
            auto [it, newSector] = m_sectors.try_emplace(cell->second.sector, Sector{.distance = distance, .stage = stage});
            auto& home = it->second;
            m_squares.insert(squareKey(square.first, square.second));
            if (newSector) {
                home.square = square;
                m_order.push_back(cell->second.sector);
            }
            if (added) {
                home.cells.push_back(key);
                ++m_places[place];
            }
            if (added || !cell->second.live) {
                cell->second.live = true;
                ++home.live;
                ++m_live;
            }
            home.distance = std::min(home.distance, distance);
            m_closest = std::min(m_closest, distance);
            m_stage = std::max(m_stage, stage);
            home.operated = std::max(home.operated, operated);
            m_operated = std::max(m_operated, operated);
        }

        // A live cell to explore from, counted as visited. A run that is to wait there only takes cells
        // where the player stands. Empty if there is none.
        // `stale` counts the attempts since some cell got nearer to the finish.
        std::optional<uint64_t> pick(std::mt19937_64& random, int stale = 0, bool wait = false) {
            if (m_live == 0) {
                return std::nullopt;
            }
            bool stuck = stale > STUCK_PATIENCE;
            double share = std::max(MIN_GREEDY, GREEDY * STUCK_PATIENCE / (STUCK_PATIENCE + stale));
            bool greedy = std::bernoulli_distribution(share)(random);
            std::vector<double> weights;
            weights.reserve(m_order.size());
            double total = 0;
            for (auto key : m_order) {
                auto const& sector = m_sectors.at(key);
                double value = weight(sector, greedy, greedy || !stuck);
                if (stuck) {
                    value /= std::pow(OPERATED_FALLOFF, std::min(m_operated - sector.operated, 3));
                }
                if (wait) {
                    double best = 0;
                    for (auto cell : sector.cells) {
                        best = std::max(best, waitWeight(m_cells.at(cell)));
                    }
                    value *= best;
                }
                weights.push_back(value);
                total += value;
            }
            if (total <= 0) {
                return std::nullopt;
            }
            auto& sector = m_sectors.at(m_order[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)]);
            weights.clear();
            double soonest = std::numeric_limits<double>::max();
            for (auto key : sector.cells) {
                if (auto const& cell = m_cells.at(key); cell.live) {
                    soonest = std::min(soonest, static_cast<double>(cell.cost));
                }
            }
            for (auto key : sector.cells) {
                auto const& cell = m_cells.at(key);
                double late = (soonest + COST_SLACK) / (static_cast<double>(cell.cost) + COST_SLACK);
                // Waiting goes on where an earlier wait got to. A jump can only begin where the player stands.
                double value = wait ? waitWeight(cell) * (1 + cell.waiting.waited)
                    : cell.live * (cell.waiting.standing ? 1 : AIRBORNE);
                weights.push_back(value * late * late / (1 + cell.visits));
            }
            auto key = sector.cells[std::discrete_distribution<size_t>(weights.begin(), weights.end())(random)];
            ++sector.picks;
            ++m_cells.at(key).visits;
            return key;
        }

        // How long waiting runs had stood by the time they reached the cell.
        int waited(uint64_t key) const {
            return m_cells.at(key).waiting.waited;
        }

        // Over `limit` live cells, forgets down to 80% of it those visited most and left behind,
        // sparing the last one of each sector while it can. Returns the forgotten keys.
        std::vector<uint64_t> evict(size_t limit) {
            std::vector<uint64_t> forgotten;
            if (m_live <= limit) {
                return forgotten;
            }
            std::vector<std::pair<double, uint64_t>> candidates;
            for (auto const& [key, cell] : m_cells) {
                if (cell.live) {
                    auto const& home = m_sectors.at(cell.sector);
                    double behind = (home.distance - m_closest) / GOAL_SCALE + 20 * (m_stage - home.stage);
                    candidates.emplace_back(cell.visits + behind, key);
                }
            }
            std::ranges::sort(candidates, std::greater{});
            size_t target = limit - limit / 5;
            for (bool spare : {true, false}) {
                for (auto [score, key] : candidates) {
                    if (m_live <= target) {
                        return forgotten;
                    }
                    auto& cell = m_cells.at(key);
                    auto& sector = m_sectors.at(cell.sector);
                    if (cell.live && !(spare && sector.live == 1)) {
                        cell.live = false;
                        --sector.live;
                        --m_live;
                        forgotten.push_back(key);
                    }
                }
            }
            return forgotten;
        }

        size_t size() const { return m_cells.size(); }
        size_t live() const { return m_live; }
        size_t sectors() const { return m_sectors.size(); }
        size_t places() const { return m_places.size(); }
        // The smallest distance to the finish and the most level checkpoints of any cell.
        float closest() const { return m_closest; }
        int stage() const { return m_stage; }

    private:
        struct Cell {
            uint64_t sector;
            size_t cost;
            int visits = 0;
            bool live = false;
            Waiting waiting{};
        };

        static double waitWeight(Cell const& cell) {
            if (!cell.live || !cell.waiting.standing) {
                return 0;
            }
            return cell.waiting.pending ? 1 : NO_SIGN_WAIT;
        }

        struct Sector {
            std::vector<uint64_t> cells{};
            size_t live = 0;
            int picks = 0;
            float distance = 0;
            int stage = 0;
            int operated = 0;
            std::pair<int, int> square{};
        };

        double weight(Sector const& sector, bool greedy, bool staged) const {
            if (sector.live == 0) {
                return 0;
            }
            // The edge of what has been explored leads further than its middle.
            auto [x, y] = sector.square;
            int open = !m_squares.contains(squareKey(x - 1, y)) + !m_squares.contains(squareKey(x + 1, y)) +
                !m_squares.contains(squareKey(x, y + 1));
            double weight = (1.0 + open) / (1 + sector.picks);
            if (greedy) {
                weight *= std::exp(-(sector.distance - m_closest) / GOAL_SCALE);
            }
            if (staged) {
                weight /= std::pow(STAGE_FALLOFF, std::min(m_stage - sector.stage, 2));
            }
            return weight;
        }

        static int64_t squareKey(int x, int y) {
            return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(y);
        }

        // The squares of the level some cell lies in, whatever the progress there.
        std::unordered_set<int64_t> m_squares;
        std::unordered_map<uint64_t, Cell> m_cells;
        std::unordered_map<uint64_t, Sector> m_sectors;
        // Cells per place.
        std::unordered_map<uint64_t, int> m_places;
        // Sector keys in the order found, so a seeded search repeats.
        std::vector<uint64_t> m_order;
        size_t m_live = 0;
        float m_closest = 1e9f;
        int m_stage = 0;
        int m_operated = 0;
    };
}

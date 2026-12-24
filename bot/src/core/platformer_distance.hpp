#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

// How far the finish is from every point of a level, going around walls instead of through them.
namespace platformer {
    struct Rect {
        float left;
        float bottom;
        float right;
        float top;
    };

    struct Waypoint {
        float x;
        float y;
        float distance;
        bool air;  // nothing to stand on below
    };

    class DistanceField {
    public:
        static constexpr float TILE = 30;
        // A tile with nothing to stand on within this many tiles below costs AIR_COST times more: jumps are
        // short, so the way along floors counts and not the one through the open sky.
        static constexpr int JUMP_HEIGHT = 4;
        static constexpr float AIR_COST = 4;
        // Added per tile of a wall that may open after all: farther than any way around it, so such walls are
        // only crossed where there is none, and in as few places as can be.
        static constexpr float THROUGH_COST = 1000 * TILE;
        static constexpr float UNREACHABLE = std::numeric_limits<float>::infinity();

        DistanceField() = default;

        DistanceField(float width, float height)
            : m_width(tile(width) + 1), m_height(tile(height) + 1), m_tiles(m_width * m_height),
              m_distance(m_width * m_height, UNREACHABLE) {}

        // Blocks the tiles whose center the rect covers. A `shut` wall can be crossed at THROUGH_COST.
        void block(Rect const& rect, bool shut = false) {
            for (int y = std::max(tile(rect.bottom), 0); y <= std::min(tile(rect.top), m_height - 1); ++y) {
                for (int x = std::max(tile(rect.left), 0); x <= std::min(tile(rect.right), m_width - 1); ++x) {
                    float cx = (x + 0.5f) * TILE;
                    float cy = (y + 0.5f) * TILE;
                    if (cx >= rect.left && cx <= rect.right && cy >= rect.bottom && cy <= rect.top) {
                        auto& tile = m_tiles[y * m_width + x];
                        tile = shut && tile != WALL ? SHUT : WALL;
                    }
                }
            }
        }

        // Where a level has a floor of its own, what lies under it is outside: the player cannot get there,
        // though the game's ground would lead anywhere. Call after blocking, before solving.
        void sealBelowFloors() {
            for (int x = 0; x < m_width; ++x) {
                int lowest = 0;
                while (lowest < m_height && !m_tiles[lowest * m_width + x]) {
                    ++lowest;
                }
                for (int y = 0; y < lowest && lowest < m_height; ++y) {
                    m_tiles[y * m_width + x] = WALL;
                }
            }
        }

        // A teleport from one point to another.
        void link(float fromX, float fromY, float toX, float toY) {
            m_links.emplace(index(toX, toY), index(fromX, fromY));
        }

        void solve(std::vector<Rect> const& finishes) {
            std::priority_queue<std::pair<float, int>, std::vector<std::pair<float, int>>, std::greater<>> queue;
            auto reach = [&](int at, float distance) {
                if (distance < m_distance[at]) {
                    m_distance[at] = distance;
                    queue.emplace(distance, at);
                }
            };
            for (auto const& rect : finishes) {
                for (int y = std::max(tile(rect.bottom), 0); y <= std::min(tile(rect.top), m_height - 1); ++y) {
                    for (int x = std::max(tile(rect.left), 0); x <= std::min(tile(rect.right), m_width - 1); ++x) {
                        reach(y * m_width + x, 0);
                    }
                }
            }
            while (!queue.empty()) {
                auto [distance, at] = queue.top();
                queue.pop();
                if (distance > m_distance[at]) {
                    continue;
                }
                int x = at % m_width;
                int y = at / m_width;
                auto step = [&](int to) {
                    if (m_tiles[to] != WALL) {
                        reach(to, distance + (supported(to) ? TILE : TILE * AIR_COST) +
                            (m_tiles[to] == SHUT ? THROUGH_COST : 0));
                    }
                };
                if (x > 0) step(at - 1);
                if (x + 1 < m_width) step(at + 1);
                if (y > 0) step(at - m_width);
                if (y + 1 < m_height) step(at + m_width);
                for (auto [it, end] = m_links.equal_range(at); it != end; ++it) {
                    reach(it->second, distance + TILE);
                }
            }
        }

        // UNREACHABLE if there is no way from around the point.
        float at(float x, float y) const {
            if (m_distance.empty()) {
                return UNREACHABLE;
            }
            float best = m_distance[index(x, y)];
            if (best != UNREACHABLE) {
                return best;
            }
            // Slopes and half blocks leave the player in a blocked tile.
            for (float dx : {-TILE, 0.f, TILE}) {
                for (float dy : {-TILE, 0.f, TILE}) {
                    best = std::min(best, m_distance[index(x + dx, y + dy)] + TILE);
                }
            }
            return best;
        }

        // The tiles the field leads through from a point to the finish, to show what it assumes.
        std::vector<Waypoint> way(float x, float y) const {
            std::vector<Waypoint> points;
            if (at(x, y) == UNREACHABLE) {
                return points;
            }
            int here = index(x, y);
            while (true) {
                points.push_back({(here % m_width + 0.5f) * TILE, (here / m_width + 0.5f) * TILE, m_distance[here],
                    !supported(here)});
                int next = here;
                auto consider = [&](int to) {
                    if (m_distance[to] < m_distance[next]) {
                        next = to;
                    }
                };
                if (here % m_width > 0) consider(here - 1);
                if (here % m_width + 1 < m_width) consider(here + 1);
                if (here >= m_width) consider(here - m_width);
                if (here + m_width < m_width * m_height) consider(here + m_width);
                for (auto const& [to, from] : m_links) {
                    if (from == here) {
                        consider(to);
                    }
                }
                if (next == here) {
                    return points;
                }
                here = next;
            }
        }

    private:
        static int tile(float position) {
            return static_cast<int>(std::floor(position / TILE));
        }

        int index(float x, float y) const {
            return std::clamp(tile(y), 0, m_height - 1) * m_width + std::clamp(tile(x), 0, m_width - 1);
        }

        // Below the level is the ground.
        bool supported(int at) const {
            for (int i = 1; i <= JUMP_HEIGHT; ++i) {
                int below = at - i * m_width;
                if (below < 0 || m_tiles[below]) {
                    return true;
                }
            }
            return false;
        }

        static constexpr uint8_t WALL = 1;
        static constexpr uint8_t SHUT = 2;

        int m_width = 0;
        int m_height = 0;
        std::vector<uint8_t> m_tiles;  // 0 is open
        std::vector<float> m_distance;
        // Teleport exit to the tiles leading there.
        std::unordered_multimap<int, int> m_links;
    };
}

#pragma once

#include "../../src/core/classic_search.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// A small model of the game for comparing search strategies: 240 ticks a second, x moves on with the ticks, the
// player only has a height. Velocities are GD's m_yVelocity; the constants are close to those of the game.
namespace toy {
    enum class Mode { Cube, Ship, Wave, Ufo, Swing, Ball };

    struct Slice {
        Mode mode;
        double floor;
        double ceiling;
        // The heights that do not kill. The second pair is another way, if there is one.
        double low = -1e9;
        double high = 1e9;
        double otherLow = 1;
        double otherHigh = 0;

        bool kills(double y) const {
            return (y < low || y > high) && (y < otherLow || y > otherHigh);
        }
    };

    struct Player {
        Mode mode = Mode::Cube;
        double y = 150;
        double velocity = 0;
        bool flipped = false;
        bool held = false;
        bool clicked = false;
        bool grounded = false;

        void press(bool down) {
            held = clicked = down;
        }

        void enter(Mode next) {
            if (mode != next) {
                mode = next;
                flipped = grounded = false;
            }
        }

        void step(double floor, double ceiling) {
            double up = flipped ? -1 : 1;
            bool click = std::exchange(clicked, clicked && mode == Mode::Ball && !grounded);
            switch (mode) {
                case Mode::Cube:
                    velocity = grounded && held ? 11.18 * up : up * std::max(velocity * up - 0.2156, -15.0);
                    break;
                case Mode::Ball:
                    if (grounded && click) {
                        flipped = !flipped;
                        velocity = flipped ? 3 : -3;
                    } else {
                        velocity = up * std::max(velocity * up - 0.13, -15.0);
                    }
                    break;
                case Mode::Ship:
                    velocity = up * std::clamp(velocity * up + (held ? 0.1078 : -0.0862), -6.4, 8.0);
                    break;
                case Mode::Wave:
                    velocity = held != flipped ? 5.77 : -5.77;
                    break;
                case Mode::Ufo:
                    velocity = click ? 7 * up : up * std::clamp(velocity * up - 0.129, -6.4, 8.0);
                    break;
                case Mode::Swing:
                    flipped = flipped != click;
                    velocity = std::clamp(velocity + (flipped ? 0.09 : -0.09), -7.0, 7.0);
                    break;
            }
            y += velocity * 0.225;
            grounded = false;
            if (y <= floor) {
                y = floor;
                velocity = std::max(velocity, 0.0);
                grounded = !flipped;
            } else if (y >= ceiling) {
                y = ceiling;
                velocity = std::min(velocity, 0.0);
                grounded = flipped;
            }
        }
    };

    // Builds levels that can be beaten: a hidden player goes first, and the obstacles are put around its way.
    class Builder {
    public:
        explicit Builder(uint64_t seed) : random(seed * 7919 + 13) {
            // Room to land before anything happens.
            idle(120, 150, 1000);
        }

        std::vector<Slice> level;

        struct Passage {
            int ticks;
            double slack;  // how far off the hidden player's height one may be
            int every = 1;  // ticks from wall to wall; 1 is a corridor
            int thickness = 1;
            double curve = 0;  // how far the way turns up or down at once
            double turnChance = 0;
            bool fork = false;  // a wider way leaves it and leads nowhere
        };

        void fly(Mode mode, Passage const& passage) {
            player.enter(mode);
            double floor = std::max(player.y - 150, 0.0);
            double ceiling = floor + 300;
            double target = player.y;
            double lastY = player.y;
            size_t begin = level.size();
            for (int i = 0; i < passage.ticks; ++i) {
                if (i % 2 == 0) {
                    if (chance(passage.turnChance)) {
                        target = std::clamp(player.y + between(-passage.curve, passage.curve), floor + 40, ceiling - 40);
                    }
                    double foreseen = player.y + (mode == Mode::Wave ? 0 : 10 * (player.y - lastY));
                    lastY = player.y;
                    bool push = (foreseen < target) != player.flipped;
                    bool hold = mode == Mode::Ship || mode == Mode::Wave ? push : push && !player.held;
                    if (hold != player.held) {
                        player.press(hold);
                    }
                }
                advance(floor, ceiling);
                if (i > 40 && i % passage.every < passage.thickness) {
                    level.back().low = player.y - passage.slack;
                    level.back().high = player.y + passage.slack;
                }
            }
            if (passage.fork) {
                addDeadEnd(begin + passage.ticks / 3, passage.slack * 1.6);
            }
            player.press(false);
            idle(30, floor, ceiling);
        }

        // Jumps over spikes that begin and end `margin` ticks from the hidden player's jump.
        void jump(int count, int margin, int longestWait) {
            player.enter(Mode::Cube);
            double floor = groundBelow();
            double ceiling = floor + 1000;
            idle(60, floor, ceiling);
            for (int i = 0; i < count; ++i) {
                idle(wait(longestWait), floor, ceiling);
                size_t start = level.size();
                hop(floor, ceiling);
                for (size_t at = start + margin; at + margin < level.size(); ++at) {
                    level[at].low = floor + 1;
                }
            }
        }

        // A ball between floor and ceiling: the side it leaves turns deadly `margin` ticks later.
        void roll(int count, int margin, int longestWait) {
            player.enter(Mode::Ball);
            double floor = groundBelow();
            double ceiling = floor + 90;
            idle(100, floor, ceiling);
            for (int i = 0; i < count; ++i) {
                idle(wait(longestWait), floor, ceiling);
                size_t start = level.size();
                hop(floor, ceiling);
                for (size_t at = start + margin; at + 2 < level.size(); ++at) {
                    (player.flipped ? level[at].low : level[at].high) = player.flipped ? floor + 1 : ceiling - 1;
                }
            }
        }

    private:
        Player player;
        classic::Random random;

        double between(double low, double high) {
            return std::uniform_real_distribution<double>(low, high)(random);
        }

        bool chance(double p) {
            return std::bernoulli_distribution(p)(random);
        }

        int wait(int longest) {
            return static_cast<int>(between(0, longest));
        }

        double groundBelow() const {
            return std::max(std::floor(player.y / 30) * 30, 0.0);
        }

        void advance(double floor, double ceiling) {
            player.step(floor, ceiling);
            level.push_back({player.mode, floor, ceiling});
        }

        void idle(int ticks, double floor, double ceiling) {
            for (int i = 0; i < ticks; ++i) {
                advance(floor, ceiling);
            }
        }

        void hop(double floor, double ceiling) {
            player.press(true);
            advance(floor, ceiling);
            player.press(false);
            while (!player.grounded) {
                advance(floor, ceiling);
            }
        }

        void addDeadEnd(size_t from, double slack) {
            auto const& first = level[from];
            double y = (first.low + first.high) / 2;
            double way = y > (first.floor + first.ceiling) / 2 ? -0.7 : 0.7;
            for (size_t at = from; at < std::min(from + 300, level.size()); ++at) {
                y = std::clamp(y + way, level[at].floor + 5, level[at].ceiling - 5);
                level[at].otherLow = y - slack;
                level[at].otherHigh = y + slack;
            }
        }
    };

    struct Kind {
        std::string name;
        int parts;
        std::function<void(Builder&)> addPart;
    };

    inline std::vector<Kind> const& kinds() {
        static std::vector<Kind> const all{
            {"easy", 4, [](Builder& b) {
                b.jump(10, 14, 120);
                b.fly(Mode::Ship, {900, 40, 120, 10, 100, 0.02});
            }},
            {"easy-wave", 4, [](Builder& b) { b.fly(Mode::Wave, {600, 28, 1, 1, 120, 0.03}); }},
            {"ship-straight", 4, [](Builder& b) { b.fly(Mode::Ship, {480, 3}); }},
            {"ship-tunnel", 5, [](Builder& b) { b.fly(Mode::Ship, {720, 2.5, 1, 1, 60, 0.03}); }},
            {"ship-gaps", 4, [](Builder& b) { b.fly(Mode::Ship, {720, 5, 90, 6, 110, 0.03}); }},
            {"ship-tight-gaps", 5, [](Builder& b) { b.fly(Mode::Ship, {720, 3, 72, 6, 130, 0.04}); }},
            {"ship-dead-ends", 3, [](Builder& b) { b.fly(Mode::Ship, {720, 9, 1, 1, 60, 0.02, true}); }},
            {"wave-corridor", 5, [](Builder& b) { b.fly(Mode::Wave, {600, 4, 1, 1, 120, 0.08}); }},
            {"wave-spam", 4, [](Builder& b) { b.fly(Mode::Wave, {360, 2.7}); }},
            {"ufo-gaps", 5, [](Builder& b) { b.fly(Mode::Ufo, {720, 6, 48, 6, 90, 0.04}); }},
            {"swing-tunnel", 5, [](Builder& b) { b.fly(Mode::Swing, {600, 5, 1, 1, 80, 0.03}); }},
            {"cube-spikes", 1, [](Builder& b) { b.jump(24, 4, 60); }},
            {"cube-tight", 1, [](Builder& b) { b.jump(40, 2, 24); }},
            {"ball", 1, [](Builder& b) { b.roll(50, 2, 30); }},
            {"extreme", 6, [](Builder& b) {
                b.fly(Mode::Ship, {480, 3, 1, 1, 60, 0.03});
                b.jump(6, 2, 30);
                b.fly(Mode::Wave, {480, 4, 1, 1, 110, 0.07});
                b.roll(10, 3, 30);
                b.fly(Mode::Ufo, {480, 7, 50, 6, 80, 0.03});
                b.fly(Mode::Ship, {480, 4, 80, 6, 110, 0.04, true});
                b.fly(Mode::Swing, {360, 6, 1, 1, 60, 0.03});
                b.fly(Mode::Wave, {240, 2.7});
            }},
        };
        return all;
    }

    inline std::vector<Slice> build(Kind const& kind, uint64_t seed) {
        Builder builder(seed);
        for (int i = 0; i < kind.parts; ++i) {
            kind.addPart(builder);
        }
        return std::move(builder.level);
    }
}

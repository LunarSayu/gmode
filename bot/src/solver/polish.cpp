#include "polish.hpp"
#include "goals.hpp"
#include "platformer.hpp"
#include "respawn.hpp"

using namespace geode::prelude;

namespace solver::detail {
    namespace {
        // After the search, input pairs are removed while the run still converges back to the found path
        // within this many progress units (two seconds), for at most this long.
        constexpr unsigned POLISH_HORIZON = 960;
        constexpr auto POLISH_TIME = std::chrono::seconds(45);
        // A polished run that fails from the start gets the last removal before the failure put back,
        // up to this many times, before the found inputs are kept instead.
        constexpr int VERIFY_REPAIRS = 20;

        // The nodes from the level start to the running exploration.
        std::vector<int> chain() {
            std::vector<int> nodes;
            for (int n = s.parent; n >= 0; n = s.nodes[n].parent) {
                nodes.push_back(n);
            }
            std::ranges::reverse(nodes);
            return nodes;
        }

        void beginTrial(PlayLayer* layer) {
            // An input without a partner is a button held to the end: nothing to remove.
            size_t partner = macro::nextOfSameButton(s.polished, s.pair);
            while (s.pair < s.polished.size() && partner == s.polished.size()) {
                partner = macro::nextOfSameButton(s.polished, ++s.pair);
            }
            if (s.pair >= s.polished.size() || Clock::now() > s.polishDeadline) {
                log::info("solver polish removed {} of {} inputs", s.found.size() - s.polished.size(), s.found.size());
                s.phase = Phase::Verify;
                replayFrom(layer, s.polished, 0);
                return;
            }
            s.partner = partner;
            auto trial = s.polished;
            trial.erase(trial.begin() + static_cast<ptrdiff_t>(partner));
            trial.erase(trial.begin() + static_cast<ptrdiff_t>(s.pair));
            unsigned changedUntil = s.polished[partner].frame;
            replayFrom(layer, std::move(trial), s.polished[s.pair].frame);
            s.nextAnchor = std::ranges::upper_bound(s.anchors, changedUntil, {}, &Anchor::frame) - s.anchors.begin();
        }

        bool converged(PlayLayer* layer, Cell const& cell) {
            return s.held == cell.held && practice_fix::sameMotion(layer->m_player1, cell.player1) &&
                (!layer->m_gameState.m_isDualMode || practice_fix::sameMotion(layer->m_player2, cell.player2)) &&
                sameCoins(cell.coins) && itemScore(layer) == cell.items && s.nextGate == cell.nextGate;
        }
    }

    void replayFrom(PlayLayer* layer, std::vector<macro::Input> inputs, unsigned frame) {
        auto anchor = std::ranges::find_if(s.anchors.rbegin(), s.anchors.rend(),
            [&](Anchor const& a) { return a.valid && a.cell->checkpoint && a.frame <= frame; });
        unsigned from = 0;
        if (anchor == s.anchors.rend()) {
            restartFromStart(layer);
        } else {
            returnTo(layer, *anchor->cell);
            from = anchor->frame;
        }
        s.replay = std::move(inputs);
        s.next = std::ranges::lower_bound(s.replay, from, {}, &macro::Input::frame) - s.replay.begin();
    }

    void rejectTrial(PlayLayer* layer) {
        ++s.pair;
        beginTrial(layer);
    }

    void acceptTrial(PlayLayer* layer, unsigned until) {
        unsigned changed = s.polished[s.pair].frame;
        for (auto& anchor : s.anchors) {
            anchor.valid &= anchor.frame <= changed || anchor.frame >= until;
        }
        s.removed.push_back({s.polished[s.pair], s.polished[s.partner]});
        s.polished = std::move(s.replay);
        beginTrial(layer);
    }

    bool repair(unsigned frame) {
        auto culprit = std::ranges::max_element(s.removed, {}, [&](auto const& pair) {
            return pair[0].frame < frame ? static_cast<int64_t>(pair[0].frame) : -1;
        });
        if (culprit == s.removed.end() || (*culprit)[0].frame >= frame || ++s.repairs > VERIFY_REPAIRS) {
            return false;
        }
        for (auto const& input : *culprit) {
            s.polished.insert(std::ranges::lower_bound(s.polished, input.frame, {}, &macro::Input::frame), input);
        }
        s.removed.erase(culprit);
        return true;
    }

    bool polishBoundary(PlayLayer* layer) {
        unsigned frame = layer->m_gameState.m_currentProgress;
        while (s.nextAnchor < s.anchors.size() && s.anchors[s.nextAnchor].frame < frame) {
            ++s.nextAnchor;
        }
        if (s.nextAnchor < s.anchors.size()) {
            auto const& anchor = s.anchors[s.nextAnchor];
            if (anchor.frame == frame && anchor.valid && converged(layer, *anchor.cell)) {
                acceptTrial(layer, frame);
                return false;
            }
        }
        if (frame > s.polished[s.partner].frame + POLISH_HORIZON) {
            rejectTrial(layer);
            return false;
        }
        return true;
    }

    void startPolish(PlayLayer* layer) {
        s.searchSeconds = secondsSince(s.started);
        for (int n : chain()) {
            auto const& node = s.nodes[n];
            s.found.insert(s.found.end(), node.inputs.begin(), node.inputs.end());
            // A platformer cell reached again by a shorter way no longer holds this node's state.
            if (auto const& cell = s.cells.at(node.cell); cell.node == n) {
                s.anchors.push_back({node.frame, &cell});
            }
        }
        s.found.insert(s.found.end(), s.inputs.begin(), s.inputs.end());
        s.polished = s.found;
        // Walking back and forth rarely reconverges exactly once an input is gone, so platformer paths
        // are only checked.
        if (layer->m_isPlatformer) {
            platformerFinished(layer);
            s.phase = Phase::Verify;
            replayFrom(layer, s.polished, 0);
            s.nextAnchor = 0;
            return;
        }
        s.phase = Phase::Polish;
        s.polishDeadline = Clock::now() + POLISH_TIME;
        beginTrial(layer);
    }
}

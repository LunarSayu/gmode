#pragma once

#include <algorithm>
#include <vector>

// The heights around the player where the level has anything to touch.
namespace bands {
    struct Band {
        float low;
        float high;

        bool operator==(Band const&) const = default;
    };

    // Joins the bands that lie no further than `gap` apart.
    inline std::vector<Band> join(std::vector<Band> bands, float gap) {
        std::ranges::sort(bands, {}, &Band::low);
        std::vector<Band> joined;
        for (auto const& band : bands) {
            if (joined.empty() || band.low > joined.back().high + gap) {
                joined.push_back(band);
            } else {
                joined.back().high = std::max(joined.back().high, band.high);
            }
        }
        return joined;
    }

    inline bool contain(std::vector<Band> const& bands, float y, float margin) {
        return std::ranges::any_of(bands, [&](Band const& band) { return y >= band.low - margin && y <= band.high + margin; });
    }
}

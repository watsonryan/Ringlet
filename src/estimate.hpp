#pragma once
#include <algorithm>
#include <cstdint>

namespace ringlet {
// A first pass cannot know how many entries an unopened subtree contains.
// Estimate remaining work at snapshot time, without a counting pass or a
// per-node weight. Only observed work can advance the estimate.
struct ScanEstimate {
    static constexpr double directory_cost = 8.;
    double previous_work = 0;

    static double work(uint64_t entries, uint64_t directories) {
        return entries + directory_cost * directories;
    }

    double update(double seconds, uint64_t entries, uint64_t closed, uint64_t outstanding) {
        const double done = work(entries, closed);
        const double delta = done - last_work;
        if (delta <= 0) return 100. * fraction;
        const double dt = std::max(.000001, seconds - last_time);
        const double speed = delta / dt;
        const double sample = std::min(1., dt / std::max(.000001, std::min(.4, seconds)));
        rate = rate ? rate + sample * (speed - rate) : speed;

        // Work already visible in the queue, including readers still enumerating.
        const double backlog =
            outstanding * (directory_cost + double(entries) / std::max<uint64_t>(1, closed));
        double remaining;
        if (previous_work > last_work) {
            // Use the previous count when available, leaving headroom for
            // additional files when a tree has grown since the last scan.
            remaining = std::max({previous_work - done, backlog, .05 * done});
        } else {
            // A depth-first scan can finish many small branches while still
            // discovering large ones. Keep a reserve for unseen work, and
            // reduce it only when the queue falls well below its recent peak.
            // Age the peak by work, so an old spike loses influence.
            pending += sample * (outstanding - pending);
            peak = std::max(pending, peak * last_work / done);
            const double pressure = std::min(1., 2. * pending / std::max(1., peak));
            const double reserve = pressure * std::max(1.5 * done, 6. * rate);
            // Keep headroom for refills and bound the effect of a fast batch.
            remaining = std::max({backlog, reserve, .25 * done, speed * .9});
        }
        fraction += (1. - fraction) * delta / (remaining + delta);
        fraction = std::min(.999, fraction);
        last_time = seconds;
        last_work = done;
        return 100. * fraction;
    }

  private:
    double fraction = 0, rate = 0, last_work = 0, last_time = 0;
    double pending = 0, peak = 0;
};
} // namespace ringlet

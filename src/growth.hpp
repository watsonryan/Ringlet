#pragma once
#include "review.hpp"
#include <iosfwd>

namespace ringlet {
struct Growth {
    std::vector<Change> rows;
    size_t total = 0;
};
// Rank disjoint changes across the entire scan. Zero limit means all.
Growth growth(const Tree& before, const Tree& after, size_t limit, bool increases_only,
              const std::atomic<bool>* cancel = nullptr);
std::string scan_date(int64_t timestamp);
void growth_report(const Tree& before, const Tree& after, unsigned limit, bool apparent, bool json,
                   std::ostream&);
} // namespace ringlet

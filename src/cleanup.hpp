#pragma once
#include "scan.hpp"
#include <iosfwd>

namespace ringlet {
struct Suggestion {
    Id id;
    std::string_view kind, reason;
    int64_t days;
    double priority;
    bool inspect_only;
};
struct SuggestionGroup {
    std::string name;
    uint64_t bytes;
    std::vector<Id> ids;
};
std::vector<Suggestion> suggestions(const Tree& tree, int64_t now, bool split_builds = false);
std::string_view category(const Suggestion& row);
bool project_root(const Tree&, Id);
std::string project(const Tree& tree, const Suggestion& row);
// Largest groups first. Each group's IDs preserve the supplied suggestion order.
std::vector<SuggestionGroup> group_suggestions(const Tree&, const std::vector<Suggestion>& rows,
                                               bool by_project = false);
std::string age(int64_t days);
void cleanup_report(const Tree& tree, bool apparent, unsigned limit, unsigned min_age, bool json,
                    std::ostream& out, const std::vector<std::string>& ignored = {});
void grouped_cleanup_report(const Tree& tree, bool apparent, unsigned limit, unsigned min_age, bool json,
                            std::ostream& out, const std::vector<std::string>& ignored = {});
} // namespace ringlet

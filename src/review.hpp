#pragma once
#include "scan.hpp"

namespace ringlet {
constexpr Id missing = UINT32_MAX;
// Store only disjoint branches. No operation here touches the filesystem.
struct Basket {
    std::vector<Id> ids;
    uint64_t total = 0;
    bool toggle(const Tree&, Id);
};
struct BasketCommand {
    std::string text, error;
    size_t folders = 0;
    bool partial = false;
};
// Check the live paths and produce shell text only. Never invokes a command.
BasketCommand basket_command(const Tree&, const Basket&);
std::vector<Id> dismissed_ids(const Tree&, const std::vector<std::string>& paths);
bool dismissed_path(const Tree&, Id, const std::vector<Id>& roots);

struct Change {
    Id before, after;
    uint64_t magnitude;
    bool decrease;
};
std::vector<Change> changes(const Tree& before, const Tree& after, Id old_dir, Id new_dir,
                            bool sort_rows = true);
Id relocate(const Tree& before, const Tree& after, Id old_id);
struct Matches {
    std::vector<Id> ids;
    uint64_t matches = 0;
    std::string error;
};
Matches search(const Tree&, std::string query, int64_t now, size_t limit = 500,
               const std::atomic<bool>* cancel = nullptr);
} // namespace ringlet

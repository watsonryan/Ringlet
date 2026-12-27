#pragma once
#include "cleanup.hpp"
#include "duplicates.hpp"
#include "growth.hpp"
#include "review.hpp"
#include <future>
#include <mutex>
#include <optional>

namespace ringlet {
enum class Tool {
    none,
    categories,
    projects,
    targets,
    changes,
    basket,
    bookmarks,
    dismissed,
    find,
    duplicates,
    copies
};
struct ToolRow {
    Id id = missing;
    std::string label, note;
    uint64_t size = 0;
    bool decrease = false;
    std::string_view reason{};
};

// A secondary list preserves the caller's folder, filter and cursor.
class Inspector {
    struct Level {
        Id before, after;
        int cursor;
    };
    std::vector<Level> trail;
    std::vector<Change> differences;
    std::vector<SuggestionGroup> groups;
    std::vector<Suggestion> candidates;
    std::vector<Suggestion> project_items;
    int group_index = 0, project_index = 0, copy_index = 0;
    bool by_project = false;
    std::atomic<bool> stop_duplicates{false}, stop_find{false};
    std::future<DuplicateResult> checking;
    std::future<Matches> searching;
    std::future<Growth> ranking;
    std::optional<Growth> increases;
    bool growth_view = false;
    std::optional<DuplicateResult> duplicates;
    std::mutex lock;
    DuplicateProgress progress;
    void render_groups(const Tree&);
    void render_changes(const Tree&);
    void render_duplicates();
    void reset(Tool next);
    void cancel_search();

  public:
    Tool mode = Tool::none;
    std::vector<ToolRow> rows;
    int cursor = 0, offset = 0;
    Id return_dir = missing;
    Basket basket;
    std::vector<Id> bookmarks, dismissed;
    Tree previous;
    std::string title, summary, empty, query;
    bool typing = false;
    bool active() const { return mode != Tool::none && return_dir == missing; }
    bool pending() const { return checking.valid() || searching.valid() || ranking.valid(); }
    bool detecting() const { return checking.valid(); }
    Id selected() const { return rows.empty() ? missing : rows[cursor].id; }
    void open(Tool next, const Tree&);
    void close();
    void update_query(const Tree&);
    void refresh_list(const Tree&);
    void toggle_dismissed(const Tree&, Id);
    bool descend(const Tree&);
    void back(const Tree&);
    void poll(const Tree&);
    void toggle_growth(const Tree&);
    bool showing_growth() const { return growth_view && trail.size() == 1; }
    void cancel_duplicates();
    void before_scan(Tree& current);
    void after_scan(const Tree& current);
    ~Inspector();
};
} // namespace ringlet

#include "inspector.hpp"
#include "text.hpp"
#include <algorithm>
#include <chrono>
#include <ctime>
#include <unordered_map>

namespace ringlet {
using namespace std;

void Inspector::reset(Tool next) {
    mode = next;
    rows.clear();
    cursor = offset = 0;
    typing = false;
    title.clear();
    summary.clear();
    empty.clear();
    return_dir = missing;
}

void Inspector::cancel_search() {
    stop_find = true;
    if (searching.valid()) searching = {};
    if (ranking.valid()) ranking = {};
}
void Inspector::cancel_duplicates() {
    if (!checking.valid()) return;
    stop_duplicates = true;
    checking.wait();
    checking = {};
    if (mode == Tool::duplicates) {
        summary = "Check canceled";
        empty = "Press 7 to check again";
    }
}
Inspector::~Inspector() {
    cancel_search();
    cancel_duplicates();
}
void Inspector::close() {
    cancel_search();
    reset(Tool::none);
    trail.clear();
    growth_view = false;
    differences.clear();
}
void Inspector::before_scan(Tree& current) {
    cancel_duplicates();
    close();
    duplicates.reset();
    increases.reset();
    candidates.clear();
    project_items.clear();
    groups.clear();
    previous = std::move(current);
    current = {};
}
void Inspector::after_scan(const Tree& current) {
    if (previous.nodes.empty()) return;
    Basket kept;
    for (auto old : basket.ids) {
        Id next = relocate(previous, current, old);
        if (next != missing) kept.toggle(current, next);
    }
    basket = std::move(kept);
    for (auto* list : {&bookmarks, &dismissed}) {
        for (auto& old : *list) old = relocate(previous, current, old);
        erase(*list, missing);
    }
}
void Inspector::toggle_dismissed(const Tree& t, Id id) {
    if (!erase(dismissed, id)) dismissed.push_back(id);
    // Groups split some recommendations into children of the dismissed path.
    candidates.clear();
    if (mode == Tool::dismissed) refresh_list(t);
}
void Inspector::render_groups(const Tree& t) {
    auto& source = mode == Tool::projects && !by_project ? project_items : candidates;
    groups = group_suggestions(t, source, mode == Tool::projects);
    title = mode == Tool::projects ? "BY PROJECT" : "BY CATEGORY";
    uint64_t total = 0;
    for (auto& g : groups) {
        total += g.bytes;
        rows.push_back({missing, clean(g.name), number(g.ids.size()) + " items", g.bytes});
    }
    summary = number(source.size()) + " items   " + bytes(total) + " to review";
    empty = "No cleanup targets found";
}
void Inspector::toggle_growth(const Tree& t) {
    if (previous.nodes.empty()) return;
    cancel_search();
    growth_view = !showing_growth();
    trail = {{0, 0, 0}};
    reset(Tool::changes);
    render_changes(t);
}

void Inspector::render_changes(const Tree& t) {
    title = "SPACE CHANGES";
    if (previous.nodes.empty()) {
        empty = "Press r to compare with this scan";
        return;
    }
    if (showing_growth()) {
        title = "WHAT GREW";
        if (!increases) {
            empty = "Comparing folders…";
            stop_find = false;
            ranking =
                async(launch::async, [this, &t] { return growth(previous, t, 500, true, &stop_find); });
            return;
        }
        differences = increases->rows;
        empty = "No growth since the previous scan";
        summary = number(increases->total) + (increases->total == 1 ? " increase" : " increases");
        if (increases->total > differences.size()) summary += "   ·   largest 500";
        for (const auto& c : differences) {
            auto name = t.path(c.after).substr(t.root.size() + (t.root != "/"));
            auto note = c.before == missing ? "New" : "was " + bytes(previous.nodes[c.before].size);
            rows.push_back(
                {c.after, clean(name) + (t.nodes[c.after].is_dir ? "/" : ""), note, c.magnitude});
        }
        return;
    }
    auto here = trail.back();
    differences = changes(previous, t, here.before, here.after);
    auto was = here.before == missing ? 0 : previous.nodes[here.before].size;
    auto now = here.after == missing ? 0 : t.nodes[here.after].size;
    summary = string(now < was ? "−" : "+") + bytes(now < was ? was - now : now - was) + " net   " +
              (trail.size() == 1
                   ? bytes(was) + " → " + bytes(now)
                   : clean((here.after == missing ? previous.path(here.before) : t.path(here.after))
                               .substr(t.root.size() + (t.root != "/"))));
    empty = "No size changes here";
    for (auto& c : differences) {
        auto& src = c.after == missing ? previous : t;
        auto id = c.after == missing ? c.before : c.after;
        auto status = c.before == missing  ? "New"
                      : c.after == missing ? "Gone"
                      : c.magnitude        ? ""
                                           : "Explore";
        rows.push_back({c.after, clean(src.name(id)) + (src.nodes[id].is_dir ? "/" : ""), status,
                        c.magnitude, c.decrease});
    }
}
void Inspector::render_duplicates() {
    title = "DUPLICATES";
    if (!duplicates) return;
    uint64_t extra = 0;
    for (auto& group : duplicates->groups) {
        extra += group.extra_bytes();
        rows.push_back(
            {missing,
             number(group.files.size()) + " copies   ·   " + bytes(group.size) + " logical each",
             "extra", group.extra_bytes()});
    }
    summary = bytes(extra) + " extra logical   " + number(duplicates->skipped) + " unverified";
    empty = "No verified duplicates";
}
void Inspector::refresh_list(const Tree& t) {
    rows.clear();
    auto& list = mode == Tool::basket ? basket.ids : mode == Tool::dismissed ? dismissed : bookmarks;
    for (auto id : list) rows.push_back({id, {}, {}, t.nodes[id].size});
    summary = number(rows.size()) + (rows.size() == 1 ? " item" : " items");
    if (mode == Tool::basket) {
        title = "REVIEW BASKET";
        summary += "   " + bytes(basket.total) + " selected";
        empty = "Basket is empty. Press Space on any item.";
    } else if (mode == Tool::dismissed) {
        title = "DISMISSED";
        empty = "No dismissed items. Press d in Cleanup.";
    } else {
        title = "BOOKMARKS";
        empty = "Press b to bookmark an item";
    }
    cursor = min(cursor, max(0, int(rows.size()) - 1));
}
void Inspector::open(Tool next, const Tree& t) {
    close();
    reset(next);
    if (next == Tool::categories || next == Tool::projects) {
        by_project = next == Tool::projects;
        if (candidates.empty()) {
            candidates = suggestions(t, time(nullptr), true);
            erase_if(candidates,
                     [&](const Suggestion& s) { return dismissed_path(t, s.id, dismissed); });
        }
        render_groups(t);
    } else if (next == Tool::changes) {
        trail.push_back({0, 0, 0});
        render_changes(t);
    } else if (next == Tool::basket || next == Tool::bookmarks || next == Tool::dismissed)
        refresh_list(t);
    else if (next == Tool::find) {
        title = "GLOBAL SEARCH";
        query.clear();
        typing = true;
        empty = "Try ext:zip size>1GB age>180d";
    } else if (next == Tool::duplicates) {
        render_duplicates();
        if (duplicates) return;
        empty = "Reading matching files   ·   x cancels";
        if (checking.valid()) return;
        stop_duplicates = false;
        progress = {};
        checking = async(launch::async, [this, &t] {
            DuplicateOptions options;
            options.cancel = &stop_duplicates;
            options.progress = [this](DuplicateProgress status) {
                lock_guard guard(lock);
                progress = std::move(status);
            };
            return find_duplicates(t, options);
        });
    }
}
void Inspector::update_query(const Tree& t) {
    cancel_search();
    cursor = offset = 0;
    rows.clear();
    summary.clear();
    empty = "Try ext:zip size>1GB age>180d";
    if (query.empty()) return;
    empty = "Searching…";
    stop_find = false;
    searching = async(launch::async, [this, &t, term = query] {
        return search(t, term, time(nullptr), 500, &stop_find);
    });
}
void Inspector::poll(const Tree& t) {
    if (ranking.valid() && ranking.wait_for(0ms) == future_status::ready) {
        increases = ranking.get();
        render_changes(t);
    }
    if (searching.valid() && searching.wait_for(0ms) == future_status::ready) {
        auto results = searching.get();
        summary = number(results.matches) + (results.matches == 1 ? " match" : " matches");
        if (results.matches > results.ids.size()) summary += "   ·   largest 500";
        empty = results.error.empty() ? "No matches" : results.error;
        for (Id id : results.ids) rows.push_back({id, {}, {}, 0});
    }
    if (!checking.valid()) return;
    if (checking.wait_for(0ms) == future_status::ready) {
        try {
            duplicates = checking.get();
            if (mode == Tool::duplicates) render_duplicates();
        } catch (const exception& e) {
            if (mode == Tool::duplicates) empty = "Check stopped. " + clean(e.what());
        }
    } else if (mode == Tool::duplicates) {
        lock_guard guard(lock);
        summary = number(progress.checked) + "/" + number(progress.candidates) + " checked   " +
                  bytes(progress.bytes_read) + " read";
    }
}

bool Inspector::descend(const Tree& t) {
    if (rows.empty()) return false;
    if (mode == Tool::categories || mode == Tool::projects) {
        unordered_map<Id, const Suggestion*> lookup;
        for (auto& s : candidates) lookup.emplace(s.id, &s);
        if (mode == Tool::categories) {
            group_index = cursor;
            project_items.clear();
            for (auto id : groups[cursor].ids) project_items.push_back(*lookup.at(id));
            reset(Tool::projects);
            render_groups(t);
        } else {
            project_index = cursor;
            auto& group = groups[cursor];
            reset(Tool::targets);
            title = "REVIEW ITEMS";
            summary = clean(group.name);
            for (Id id : group.ids) {
                auto& s = *lookup.at(id);
                rows.push_back({id, {}, string(s.kind), t.nodes[id].size, false, s.reason});
            }
        }
        return true;
    }
    if (mode == Tool::changes) {
        auto c = differences[cursor];
        if ((c.before != missing && previous.nodes[c.before].is_dir) ||
            (c.after != missing && t.nodes[c.after].is_dir)) {
            trail.push_back({c.before, c.after, cursor});
            reset(Tool::changes);
            render_changes(t);
            return true;
        }
    }
    if (mode == Tool::duplicates) {
        copy_index = cursor;
        auto& group = duplicates->groups[cursor];
        reset(Tool::copies);
        title = "IDENTICAL CONTENT";
        summary = number(group.files.size()) + " copies   " + bytes(group.size) + " logical each";
        for (auto id : group.files) rows.push_back({id, {}, "Logical", group.size});
        return true;
    }
    return false;
}
void Inspector::back(const Tree& t) {
    if (mode == Tool::changes && trail.size() > 1) {
        auto here = trail.back();
        trail.pop_back();
        reset(Tool::changes);
        render_changes(t);
        cursor = here.cursor;
    } else if (mode == Tool::targets) {
        reset(Tool::projects);
        render_groups(t);
        cursor = project_index;
    } else if (mode == Tool::projects && !by_project) {
        reset(Tool::categories);
        render_groups(t);
        cursor = group_index;
    } else if (mode == Tool::copies) {
        reset(Tool::duplicates);
        render_duplicates();
        cursor = copy_index;
    } else
        close();
}
} // namespace ringlet

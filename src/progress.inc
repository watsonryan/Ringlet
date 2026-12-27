struct ScanTimes {
    Clock::time_point start = Clock::now();
    double first = -1, scan = 0, first_map = -1;
    unsigned readers = 1, peak = 1, images = 0;
    double ms() const { return chrono::duration<double, milli>(Clock::now() - start).count(); }
    static string display(double value) {
        return value < 1 ? "<1 ms" : to_string(static_cast<uint64_t>(value)) + " ms";
    }
    void result() {
        if (first < 0) first = ms();
    }
    void print() const {
        if (first < 0) return;
        cerr << "first_result_ms=" << first << " scan_ms=" << scan << " peak_readers=" << peak;
        if (images) cerr << " first_map_ms=" << first_map << " preview_frames=" << images;
        cerr << '\n';
    }
};

MapStyle next_style(MapStyle style) {
    return style == MapStyle::sunburst  ? MapStyle::treemap
           : style == MapStyle::treemap ? MapStyle::flame
                                        : MapStyle::sunburst;
}

// Keep at most one encode in flight. Each chart owns the exact rows that
// produced it, so a click cannot be redirected by a later ranking change.
struct ProgressiveMap {
    struct Image {
        LiveMap map;
        vector<ScanProgress::Item> items;
        unsigned version = 0;
    };
    Image shown;
    future<Image> job;
    Clock::time_point next{};
    unsigned version = 0;
    bool pending = false;
    // Match the swatch to the visible image even if the latest list has
    // reordered its rows or an "Other seen" sector occupies a rank.
    int accent(const ScanProgress::Item& item, int fallback) const {
        if (!shown.map.encoded) return swatch(fallback);
        for (size_t i = 0; i < shown.map.rows.size(); ++i) {
            auto j = shown.map.rows[i];
            if (j < shown.items.size() && shown.items[j].name == item.name) return swatch(i);
        }
        return quiet;
    }
    int cols = 0, lines = 0;
    double aspect = 0;
    static constexpr int x = 2, y = 3;
    void invalidate() {
        ++version;
        shown = {};
        pending = true;
        next = {};
    }
    bool poll() {
        if (!job.valid() || job.wait_for(0ms) != future_status::ready) return false;
        auto result = job.get();
        if (result.version != version || !result.map.encoded) return false;
        shown = std::move(result);
        return true;
    }
    void layout(Frame& f) {
        const int w = f.w - 4, h = f.h - 13;
        double a = f.term.cell_aspect();
        if (cols != w || lines != h || aspect != a) {
            cols = w;
            lines = h;
            aspect = a;
            invalidate();
        }
    }
    void queue(const ScanProgress& p, MapStyle style, const ScanTimes& times) {
        if (!pending || job.valid() || Clock::now() < next || !p.folder_bytes || p.largest.empty() ||
            times.ms() < 32 || p.percent_done == 100)
            return;
        pending = false;
        next = Clock::now() + 250ms;
        job =
            async(launch::async, [s = p, style, w = cols, h = lines, a = aspect, v = version]() mutable {
                auto map = draw_preview(s, style, w, h, a);
                return Image{std::move(map), std::move(s.largest), v};
            });
    }
    const ScanProgress::Item* pick(int col, int row) const {
        if (!shown.map.encoded) return nullptr;
        int i = shown.map.layout.hit((col - x + .5) / cols, (row - y + .5) / lines);
        if (i < 0 || size_t(i) >= shown.map.rows.size()) return nullptr;
        auto j = shown.map.rows[i];
        return j < shown.items.size() ? &shown.items[j] : nullptr;
    }
};

bool load(Frame& f, Tree& tree, const Tree& previous, const string& root, Options& o, MapStyle& style,
          ScanTimes& times, Id& focus, ProgressiveMap& chart) {
    focus = 0;
    atomic<bool> stop{false};
    atomic<Id> request{0}, priority{0};
    mutex lock;
    ScanProgress current{0, 0, root, {}};
    bool changed = true;
    auto opts = o.scan;
    opts.cancel = &stop;
    opts.preview_dir = &request;
    opts.priority_dir = &priority;
    if (!previous.nodes.empty()) opts.previous = &previous;
    opts.progress = [&](ScanProgress update) {
        lock_guard guard(lock);
        current = std::move(update);
        changed = true;
    };
    times = {};
    auto task = async(launch::async, [&] {
        auto result = scan(root, opts);
        times.scan = times.ms();
        return result;
    });
    ScanProgress p;
    chart.invalidate();
    string folder = root, preferred;
    vector<pair<Id, size_t>> parents;
    Id selected = 0;
    size_t pos = 0;
    int top = 0, visible = 0;
    bool graphics = false;
    auto last_data = times.start, next_status = times.start + 1s;
    auto prioritize = [&](Id id, string name) {
        priority = id;
        preferred = std::move(name);
    };
    auto open = [&](const ScanProgress::Item& item) {
        if (item.id == missing || !item.is_dir) return;
        parents.emplace_back(focus, folder.size());
        if (!folder.ends_with('/')) folder += '/';
        folder += item.name;
        focus = item.id;
        request = focus;
        prioritize(focus, item.name);
        selected = 0;
        chart.invalidate();
    };
    // Wake immediately at completion, including for very small trees.
    while (task.wait_for(times.first < 0 ? 6ms : 16ms) != future_status::ready) {
        bool dirty = f.last.empty();
        for (int i = 0; i < 256; ++i) {
            auto event = f.term.read(0);
            auto& key = event.key;
            if (key.empty()) break;
            if (key == "q" || key == "quit" || key == "esc") {
                stop = true;
                return false;
            }
            if (key == "redraw") {
                f.last.clear();
                chart.invalidate();
                dirty = true;
                continue;
            }
            if (key == "N") {
                o.nerd_font = !o.nerd_font;
                dirty = true;
                continue;
            }
            if (key == "m" && graphics) {
                style = next_style(style);
                chart.invalidate();
                dirty = true;
                continue;
            }
            if (key == "left" || key == "h" || key == "backspace" || key == "rightclick") {
                if (!parents.empty()) {
                    selected = focus;
                    focus = parents.back().first;
                    folder.resize(parents.back().second);
                    parents.pop_back();
                    request = focus;
                    chart.invalidate();
                }
                prioritize(focus, focus ? folder.substr(folder.rfind('/') + 1) : "");
                dirty = true;
                continue;
            }
            if (key == "click" && graphics) {
                if (auto item = chart.pick(event.x, event.y)) {
                    open(*item);
                    dirty = true;
                    continue;
                }
            }
            if (p.folder != focus || !visible) continue;
            if (key == "click" && event.y >= top && event.y < top + visible) {
                auto target = size_t(event.y - top);
                if (target == pos)
                    key = "enter";
                else {
                    pos = target;
                    key = "p";
                }
            }
            if (key == "up" || key == "k" || key == "wheelup") {
                if (pos) --pos;
            } else if (key == "down" || key == "j" || key == "wheeldown") {
                if (pos + 1 < size_t(visible)) ++pos;
            } else if (key == "enter" || key == "right" || key == "l") {
                open(p.largest[pos]);
                dirty = true;
                continue;
            } else if (key != "p")
                continue;
            const auto& item = p.largest[pos];
            selected = item.id;
            if (item.is_dir && item.id != missing) prioritize(item.id, item.name);
            dirty = true;
        }
        {
            lock_guard guard(lock);
            if (changed) {
                changed = false;
                p = std::move(current);
                last_data = Clock::now();
                next_status = last_data + 1s;
                chart.pending = dirty = true;
            }
        }
        // Process clicks against the image the user saw, before promoting a new one.
        const bool image_ready = chart.poll();
        if (Clock::now() >= next_status) {
            next_status += 1s;
            dirty = true;
        }
        if (!dirty && !image_ready) {
            if (graphics && p.folder == focus) chart.queue(p, style, times);
            continue;
        }
        f.begin();
        graphics = o.graphics && o.color && f.w >= 44 && f.h >= 22;
        if (graphics) chart.layout(f);
        int y = graphics ? 0 : max(0, (f.h - 14) / 2);
        top = graphics ? f.h - 8 : y + 6;
        visible = p.folder == focus ? min(int(p.largest.size()), max(0, min(5, f.h - top - 2))) : 0;
        pos = 0;
        for (int i = 0; i < visible; ++i)
            if (p.largest[i].id == selected && selected != missing) pos = i;
        string title = (o.nerd_font ? "\uf0e7  " : "◉  ") + string(f.w >= 64 ? "RINGLET    " : "") +
                       (opts.quick ? "Quick scan" : "Scanning");
        f.put(2, y, title, mint, base, true);
        int right = f.w - 2;
        if (f.w >= 72) {
            string readers = to_string(p.workers) + (p.workers == 1 ? " reader max" : " readers max");
            right -= width(readers);
            f.put(right, y, readers, quiet);
            right -= 3;
        }
        double elapsed = times.ms();
        const int hundredths = int(p.percent_done * 100);
        string status = to_string(hundredths / 100) + "." + to_string((hundredths / 10) % 10);
        if (elapsed > 20000 || hundredths >= 9000) status += to_string(hundredths % 10);
        status = p.percent_done == 100 ? "100% done" : status + "% est.";
        int cells = min(42, right - width(title) - 17);
        if (cells >= 4) {
            static constexpr const char* partial[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
            int segments = int(p.percent_done * cells * 8 / 100);
            string fill = repeat("█", segments / 8) + partial[segments % 8];
            f.put(right - 13 - cells, y, repeat(o.color ? " " : "·", cells), quiet, panel);
            f.put(right - 13 - cells, y, fill, mint, panel);
        }
        f.put(right - 11, y, pad(status, 11, true), mint, base, true);
        string details =
            number(p.items) + " items   ·   " + bytes(p.bytes) + "   ·   " + ScanTimes::display(elapsed);
        if (elapsed > 0) {
            auto rate = "   ·   " + number(uint64_t(p.items * 1000. / elapsed)) + " items/s";
            if (width(details) + width(rate) <= f.w - 4) details += rate;
        }
        f.put(2, y + 1, fit(details, f.w - 4));
        auto pending = Clock::now() - last_data >= 1s
                           ? "Waiting for data…"
                           : number(p.pending_dirs) +
                                 (p.pending_dirs == 1 ? " folder pending" : " folders pending");
        if (width(details) + width(pending) + 7 <= f.w)
            f.put(f.w - width(pending) - 2, y + 1, pending, quiet);
        f.put(2, y + 2, fit(short_path(folder), f.w - 4, true), quiet);
        if (graphics && chart.shown.map.encoded)
            f.image = {chart.shown.map.encoded, chart.x, chart.y, chart.lines};
        string heading =
            p.recursive ? "Largest so far   ·   partial sizes" : "Direct sizes so far   ·   partial";
        f.put(2, top - 1, fit(heading, f.w - 4), quiet);
        if (!visible) f.put(2, top, "Waiting for entries…", quiet);
        int span = f.w >= 64 ? min(24, f.w / 4) : 0;
        for (int i = 0; i < visible; ++i) {
            const auto& item = p.largest[i];
            int row = top + i, accent = graphics ? chart.accent(item, i) : swatch(i);
            bool active = size_t(i) == pos;
            f.put(2, row, active ? "▶" : " ", mint);
            string label = (o.nerd_font ? nerd_icon(item.name, item.is_dir) : "") + clean(item.name) +
                           (item.is_dir ? "/" : "");
            f.put(4, row, fit(label, f.w - span - 19), active ? mint : ink, base, active);
            if (span)
                f.put(f.w - span - 14, row, bar(item.bytes, p.largest.front().bytes, span), accent);
            f.put(f.w - 12, row, pad(bytes(item.bytes), 10, true), ink, base, true);
        }
        if (!preferred.empty())
            f.put(2, f.h - 2, "Priority   " + fit(clean(preferred), f.w - 15, true), gold);
        else
            f.put(2, f.h - 2, fit(short_path(p.path), f.w - 4, true), quiet);
        auto keys = f.w < 64   ? "↑↓ move   p first   ↵ open   q stop"
                    : graphics ? "↑↓ prioritize   ↵ open   ← up   p first   m map   q cancel"
                               : "↑↓ prioritize   ↵ open   ← up   p first   q cancel";
        f.put(2, f.h - 1, fit(keys, f.w - 4), quiet);
        f.flush();
        if (visible && f.w >= 40 && p.largest.front().bytes) times.result();
        if (graphics && image_ready && chart.shown.map.encoded) {
            if (!times.images++) times.first_map = times.ms();
        }
        if (graphics && visible) chart.queue(p, style, times);
    }
    tree = task.get();
    chart.invalidate(); // Discard obsolete image jobs without delaying the final screen.
    times.peak = current.peak_workers;
    times.readers = current.workers;
    return true;
}

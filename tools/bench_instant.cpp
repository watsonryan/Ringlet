// c++ -std=c++20 -O2 tools/bench_instant.cpp -lutil -o build/bench_instant
// build/bench_instant [--graphics] build/ringlet src 7 build/ringlet-before-instant
// build/bench_instant --progress build/ringlet DIRECTORY
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <poll.h>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif

namespace {
using namespace std;
using Clock = chrono::steady_clock;

struct Progress {
    struct Update {
        double ms;
        double percent = -1;
        long long items = -1;
    };
    vector<Update> frames;
    Update current{};
    bool changed = false;

    // Ringlet may redraw only the count or only the estimate. Carry forward
    // the other value until the next terminal frame changes its row.
    void field(string_view s) {
        if (s.ends_with("% est.") || s.ends_with("% done")) {
            string number(s.substr(0, s.size() - 6));
            char* end = nullptr;
            auto percent = strtod(number.c_str(), &end);
            if (end != number.c_str() && !*end && percent >= 0 && percent <= 100) {
                current.percent = percent;
                changed = true;
            }
        } else if (auto pos = s.find(" items   ·"); pos != s.npos) {
            string digits(s.substr(0, pos));
            erase(digits, ',');
            long long items;
            auto [end, ec] = from_chars(digits.data(), digits.data() + digits.size(), items);
            if (ec == errc{} && end == digits.data() + digits.size()) {
                current.items = items;
                changed = true;
            }
        }
    }

    void commit(double ms) {
        if (!changed) return;
        current.ms = ms;
        frames.push_back(current);
        changed = false;
    }

    void report(double done) const {
        cout << "100x28 PTY, elapsed since launch\n"
             << "   Time ms   Visible %    Held ms           Items\n"
             << fixed << setprecision(1);
        double since = 0, longest = 0, jump = 0, previous = -1;
        for (size_t i = 0; i < frames.size(); ++i) {
            const auto [ms, pct, items] = frames[i];
            const auto until = i + 1 < frames.size() ? frames[i + 1].ms : done;
            if (pct != previous) {
                if (previous >= 0 && pct < 100) jump = max(jump, pct - previous);
                since = ms;
                previous = pct;
            }
            if (pct >= 0 && pct < 100) longest = max(longest, until - since);
            cout << setw(10) << ms;
            if (pct >= 0)
                cout << setw(12) << pct << setw(11) << until - since;
            else
                cout << setw(12) << "-" << setw(11) << "-";
            cout << setw(16) << (items < 0 ? "-" : to_string(items)) << '\n';
        }
        cout << "CONTENTS at " << done << " ms\n";
        if (previous < 0) {
            cout << "No estimated percentage was displayed.\n";
            return;
        }
        cout << "Longest unchanged estimate " << longest << " ms\n"
             << "Largest jump between estimates " << jump << " percentage points\n";
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            if (it->percent < 0 || it->percent >= 100) continue;
            cout << "Gap to completion " << 100 - it->percent << " percentage points\n";
            break;
        }
    }
};

struct Trial {
    double first = 0, done = 0, first_map = 0;
    unsigned previews = 0;
    size_t scanned = 0;
    bool live = false, contents = false, named = false;
    Progress* progress = nullptr;

    // Ringlet positions fields with CSI row;column H. Require a name and
    // formatted size on one selected row, even if the heading arrived earlier.
    void text(string_view s, double ms, bool graphics) {
        int row = 0, selected = -1;
        bool name = false;
        while (!s.empty()) {
            if (s.starts_with("\033[")) {
                s.remove_prefix(2);
                auto end = s.find_first_of("HJKhml");
                if (end == s.npos) break;
                if (s[end] == 'H') from_chars(s.data(), s.data() + end, row);
                s.remove_prefix(end + 1);
                continue;
            }
            auto field = s.substr(0, s.find("\033["));
            s.remove_prefix(field.size());
            if (field.starts_with("Largest so far")) live = true;
            if (field.starts_with("CONTENTS  1/")) contents = true;
            if (field == "CONTENTS  0/0") throw runtime_error("use a directory with at least one item");
            if (progress && !contents) progress->field(field);
            if (field == "▶" || (contents && field == "▸")) {
                selected = row;
                name = false;
            } else if (row == selected && field.find_first_not_of(' ') != field.npos && field != "▎" &&
                       !field.starts_with("━") && !field.starts_with("·")) {
                if (name && field.ends_with("B") &&
                    field.find_first_of(contents ? "0123456789" : "123456789") != field.npos)
                    named = true;
                name = true;
            }
        }
        if (progress && !contents) progress->commit(ms);
        if (!first && (live || contents) && named) first = ms;
        if (contents && !graphics) done = ms;
    }

    // Text updates end with SGR reset. A separate image write follows in
    // graphics mode. Only a PNG following CONTENTS completes the scan.
    void consume(string& buf, double ms, bool graphics) {
        constexpr auto reset = "\033[0m"sv;
        constexpr auto png = "\033]1337;File="sv;
        while (!done) {
            if (buf.starts_with(png)) {
                auto end = buf.find('\a', scanned);
                if (end == buf.npos) {
                    scanned = buf.size();
                    return;
                }
                scanned = 0;
                auto image = string_view(buf).substr(0, end);
                if (image.find(":iVBORw0KGgo") == image.npos) throw runtime_error("expected inline PNG");
                if (!first_map) first_map = ms;
                if (contents)
                    done = ms;
                else
                    ++previews;
                buf.erase(0, end + 1);
            } else {
                auto end = buf.find(reset);
                if (end == buf.npos) return;
                text(string_view(buf).substr(0, end), ms, graphics);
                buf.erase(0, end + reset.size());
            }
        }
    }
};

Trial run(const char* app, const char* dir, bool graphics, Progress* progress = nullptr) {
    int fd;
    winsize size{28, 100, 1000, 560};
    const auto start = Clock::now();
    pid_t pid = forkpty(&fd, nullptr, nullptr, &size);
    if (pid < 0) throw runtime_error("forkpty failed");
    if (!pid) {
        execlp(app, app, "--explore", "--color", graphics ? "--graphics" : "--no-graphics", "--", dir,
               nullptr);
        _exit(127);
    }

    Trial trial;
    trial.progress = progress;
    string buffer;
    try {
        for (;;) {
            pollfd in{fd, POLLIN, 0};
            int r = poll(&in, 1, 15000);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) throw runtime_error("timed out waiting for the folder view or final PNG");
            char chunk[32768];
            auto n = read(fd, chunk, sizeof chunk);
            const double ms = chrono::duration<double, milli>(Clock::now() - start).count();
            if (n < 0 && errno == EINTR) continue;
            if (!n || (n < 0 && errno == EIO)) break;
            if (n < 0) throw runtime_error("PTY read failed");
            if (trial.done) continue;
            buffer.append(chunk, n);
            trial.consume(buffer, ms, graphics);
            if (buffer.size() > 2 * 1024 * 1024) throw runtime_error("unrecognized terminal output");
            if (trial.done && write(fd, "q", 1) != 1) throw runtime_error("PTY write failed");
        }
    } catch (...) {
        close(fd);
        kill(pid, SIGKILL);
        while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
        }
        throw;
    }
    close(fd);
    int status;
    if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status) || !trial.done)
        throw runtime_error(string(app) + " did not complete the requested view");
    if (!trial.named) throw runtime_error("no named row with size found");
    if (!trial.first) trial.first = trial.done;
    return trial;
}

void report(string_view label, const vector<Trial>& runs, bool graphics) {
    cout << left << setw(12) << label << right << fixed << setprecision(2);
    for (auto metric : {&Trial::first, &Trial::done}) {
        vector<double> times;
        for (const auto& run : runs) times.push_back(run.*metric);
        sort(times.begin(), times.end());
        double median = (times[(times.size() - 1) / 2] + times[times.size() / 2]) / 2;
        cout << setw(13) << median << setw(12) << times.back();
    }
    unsigned early = 0, images = 0;
    for (auto& run : runs) {
        early += run.live && run.first < run.done;
        images += run.previews;
    }
    cout << setw(12) << early;
    if (graphics) {
        vector<double> maps;
        for (const auto& run : runs) maps.push_back(run.first_map);
        sort(maps.begin(), maps.end());
        cout << setw(13) << images << setw(13)
             << (maps[(maps.size() - 1) / 2] + maps[maps.size() / 2]) / 2 << setw(13) << maps.back();
    }
    cout << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    bool graphics = argc > 1 && string_view(argv[1]) == "--graphics";
    bool progress = argc > 1 && string_view(argv[1]) == "--progress";
    if (graphics || progress) {
        --argc;
        ++argv;
    }
    if (argc < 3 || argc > 5 || (progress && argc != 3)) {
        cerr << "Usage: bench_instant [--graphics] RINGLET DIRECTORY [ROUNDS [OLD_RINGLET]]\n"
             << "       bench_instant --progress RINGLET DIRECTORY\n";
        return 2;
    }
    int rounds = 7;
    if (argc >= 4) {
        string_view s(argv[3]);
        auto [end, ec] = from_chars(s.data(), s.data() + s.size(), rounds);
        if (ec != errc{} || end != s.data() + s.size() || rounds < 1)
            throw invalid_argument("rounds must be a positive integer");
    }
    setenv("TERM", "xterm-256color", 1);
    setenv("TERM_PROGRAM", "iTerm.app", 1);
    for (auto key : {"TMUX", "STY", "ZELLIJ", "ZELLIJ_SESSION_NAME"}) unsetenv(key);
    auto dir = filesystem::canonical(argv[2]);
    if (!filesystem::is_directory(dir)) throw invalid_argument("expected a directory");
    if (progress) {
        Progress trace;
        auto trial = run(argv[1], dir.c_str(), false, &trace);
        trace.report(trial.done);
        return 0;
    }
    int count = argc == 5 ? 2 : 1;
    const char* apps[] = {argv[1], count == 2 ? argv[4] : nullptr};
    vector<Trial> samples[2];
    for (int r = 0; r < rounds; ++r) {
        for (int k = 0; k < count; ++k) {
            int i = (r + k) % count;
            samples[i].push_back(run(apps[i], dir.c_str(), graphics));
        }
    }
    cout << "100x28 PTY, " << rounds << " runs per app, launch to first item and completion (ms)\n"
         << "Program        First med   First max     Done med    Done max  Early runs";
    if (graphics) cout << "  Preview PNG      Map med      Map max";
    cout << '\n';
    report(count == 2 ? "new" : "ringlet", samples[0], graphics);
    if (count == 2) report("old", samples[1], graphics);
} catch (const std::exception& e) {
    cerr << "bench_instant: " << e.what() << '\n';
    return 1;
}

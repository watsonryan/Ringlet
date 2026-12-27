// c++ -O2 -std=c++20 tools/bench_ui.cpp -lutil -o build/bench_ui
// build/bench_ui build/ringlet src 10 5 build/ringlet-baseline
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
struct Session {
    int fd = -1;
    pid_t pid;
    string buffer;

    Session(const char* app, const char* dir, int limit = 0) {
        winsize size{28, 100, 1000, 560};
        pid = forkpty(&fd, nullptr, nullptr, &size);
        if (pid < 0) throw runtime_error("forkpty failed");
        if (pid) return;
        if (limit)
            execlp(app, app, "--json", "--depth", "1", "--limit", to_string(limit).c_str(), "--", dir,
                   nullptr);
        else
            execlp(app, app, "--map", "--color", "--", dir, nullptr);
        _exit(127);
    }

    ~Session() {
        close(fd);
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
    }

    bool receive() {
        pollfd in{fd, POLLIN, 0};
        if (poll(&in, 1, 10000) <= 0)
            throw runtime_error("timed out waiting for Ringlet. Check graphics support and selection");
        char chunk[32768];
        auto count = read(fd, chunk, sizeof chunk);
        if (!count || (count < 0 && errno == EIO)) return false;
        if (count < 0) throw runtime_error("PTY read failed");
        buffer.append(chunk, count);
        return true;
    }

    void send(string_view keys) {
        if (write(fd, keys.data(), keys.size()) != ssize_t(keys.size()))
            throw runtime_error("PTY write failed");
    }

    // One complete inline PNG, ending at BEL. Keep the footer preceding it.
    string frame() {
        size_t start = 0, end;
        while ((end = buffer.find('\a', start)) == string::npos) {
            start = buffer.size();
            if (!receive()) throw runtime_error("exited before a complete PNG");
            if (buffer.find("Map unavailable", start > 16 ? start - 16 : 0) != string::npos)
                throw runtime_error("map unavailable. Use a graphics-enabled build");
        }
        string frame = buffer.substr(0, end + 1);
        buffer.erase(0, end + 1);
        if (frame.find("\033]1337;File=inline=1") == string::npos ||
            frame.find(":iVBORw0KGgo") == string::npos)
            throw runtime_error("unexpected inline image format");
        return frame;
    }

    void finish() {
        while (receive()) {
        }
        int status = 0;
        if (waitpid(pid, &status, 0) != pid) throw runtime_error("waitpid failed");
        pid = -1;
        if (!WIFEXITED(status) || WEXITSTATUS(status)) throw runtime_error("Ringlet failed");
    }
};

// Read the expected rank from the non-interactive report outside the timed region.
// The benchmark targets ordinary source trees with short, unescaped basenames.
string target(const char* app, const char* dir, int moves) {
    Session report(app, dir, moves + 1);
    report.finish();
    constexpr auto prefix = "{\"path\":\""sv;
    size_t start = 0;
    for (int i = 0; i <= moves; ++i) {
        start = report.buffer.find(prefix, start);
        if (start == string::npos) throw runtime_error("fewer entries than moves + 1");
        start += prefix.size();
    }
    auto path = report.buffer.substr(start, report.buffer.find('"', start) - start);
    string name = filesystem::path(path).filename();
    if (name.empty() || name.size() > 60 || name.find('\\') != string::npos)
        throw runtime_error("use a target directory with short, simple names");
    return "/" + name + "\033";
}

struct Sample {
    double ms;
    size_t bytes = 0, frames = 0;
};

Sample measure(const char* app, const char* dir, const string& keys, const string& expected) {
    Session session(app, dir);
    // Live scans may emit several provisional maps before the browser opens.
    while (session.frame().find("z list") == string::npos) {
    }
    Sample sample{};
    auto start = Clock::now();
    session.send(keys);
    do {
        auto frame = session.frame();
        sample.bytes += frame.size();
        ++sample.frames;
        if (frame.find(expected) != string::npos) break;
        if (sample.frames >= keys.size()) throw runtime_error("wrong final selection");
    } while (true);
    sample.ms = chrono::duration<double, milli>(Clock::now() - start).count();
    session.send("q");
    session.finish();
    return sample;
}

int positive(string_view s) {
    int n;
    auto [end, ec] = from_chars(s.data(), s.data() + s.size(), n);
    if (ec != errc{} || end != s.data() + s.size() || n < 1 || n > 1000)
        throw invalid_argument("moves and rounds must be in 1..1000");
    return n;
}
} // namespace

int main(int argc, char** argv) try {
    if (argc < 3 || argc > 6) {
        cerr << "Usage: bench_ui RINGLET DIRECTORY [MOVES [ROUNDS [OLD_RINGLET]]]\n";
        return 2;
    }
    setenv("TERM", "xterm-256color", 1);
    setenv("TERM_PROGRAM", "iTerm.app", 1);
    for (auto key : {"TMUX", "STY", "ZELLIJ", "ZELLIJ_SESSION_NAME"}) unsetenv(key);
    auto dir = filesystem::canonical(argv[2]);
    int moves = argc > 3 ? positive(argv[3]) : 10;
    int rounds = argc > 4 ? positive(argv[4]) : 5;
    int count = argc == 6 ? 2 : 1;
    const char* apps[] = {argv[1], count == 2 ? argv[5] : nullptr};
    auto expected = target(apps[0], dir.c_str(), moves);
    if (count == 2 && target(apps[1], dir.c_str(), moves) != expected)
        throw runtime_error("new and old binaries disagree on destination");
    string keys(moves, 'j');
    vector<Sample> samples[2];
    for (int r = 0; r < rounds; ++r) {
        for (int k = 0; k < count; ++k) {
            int i = (r + k) % count;
            samples[i].push_back(measure(apps[i], dir.c_str(), keys, expected));
        }
    }
    cout << "100x28 iTerm PTY, " << rounds << " runs, " << moves << " j keys, verified row " << moves + 1
         << "\nMedians         Wall ms       PTY bytes    PNG frames\n";
    for (int i = 0; i < count; ++i) {
        auto median = [&](auto field) {
            vector<double> values;
            for (const auto& s : samples[i]) values.push_back(s.*field);
            sort(values.begin(), values.end());
            return (values[(rounds - 1) / 2] + values[rounds / 2]) / 2;
        };
        cout << left << setw(12)
             << (i            ? "old"
                 : count == 2 ? "new"
                              : "ringlet")
             << right << fixed << setprecision(2) << setw(11) << median(&Sample::ms) << setprecision(1)
             << setw(16) << median(&Sample::bytes) << setw(14) << median(&Sample::frames) << '\n';
    }
} catch (const std::exception& e) {
    std::cerr << "bench_ui: " << e.what() << '\n';
    return 1;
}

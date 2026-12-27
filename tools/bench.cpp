// c++ -std=c++20 -O2 tools/bench.cpp -o build/bench
// build/bench ./build/ringlet ~/Downloads 7 [./build/ringlet-before]
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace {
struct Sample {
    double wall, user, system;
    long max_rss;
};

double milliseconds(timeval t) { return t.tv_sec * 1000.0 + t.tv_usec / 1000.0; }

enum class Task { summary, cleanup, du };

Sample run(const char* program, const char* path, Task task, std::string* summary = nullptr) {
    using Clock = std::chrono::steady_clock;
    int output[2]{};
    if (summary && pipe(output) < 0) throw std::system_error(errno, std::generic_category(), "pipe");
    const auto start = Clock::now();
    pid_t child = fork();
    if (child < 0) throw std::system_error(errno, std::generic_category(), "fork");
    if (child == 0) {
        if (summary) close(output[0]);
        int sink = summary ? output[1] : open("/dev/null", O_WRONLY);
        if (sink < 0 || dup2(sink, STDOUT_FILENO) < 0) {
            perror("redirect stdout");
            _exit(126);
        }
        if (sink != STDOUT_FILENO) close(sink);
        if (task == Task::du)
            execl(program, program, "-sk", path, nullptr);
        else if (task == Task::cleanup && summary)
            execlp(program, program, "--cleanup", "--json", "--limit", "0", "--", path, nullptr);
        else if (task == Task::cleanup)
            execlp(program, program, "--cleanup", "--", path, nullptr);
        else if (summary)
            execlp(program, program, "--json", "--depth", "0", "--", path, nullptr);
        else
            execlp(program, program, "--depth", "0", "--", path, nullptr);
        perror(program);
        _exit(127);
    }

    int read_error = 0;
    if (summary) {
        close(output[1]);
        char buf[4096];
        for (;;) {
            auto n = read(output[0], buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n < 0) read_error = errno;
            if (n <= 0) break;
            summary->append(buf, static_cast<size_t>(n));
        }
        close(output[0]);
    }
    int status = 0;
    rusage usage{};
    // wait4 returns the resource usage of this child alone.
    while (wait4(child, &status, 0, &usage) < 0) {
        if (errno != EINTR) throw std::system_error(errno, std::generic_category(), "wait4");
    }
    auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
    if (read_error) throw std::system_error(read_error, std::generic_category(), "read summary");
    if (WIFSIGNALED(status))
        throw std::runtime_error(std::string(program) + " killed by signal " +
                                 std::to_string(WTERMSIG(status)));
    if (!WIFEXITED(status) || WEXITSTATUS(status))
        throw std::runtime_error(std::string(program) + " failed, benchmark aborted");
    return {elapsed.count(), milliseconds(usage.ru_utime), milliseconds(usage.ru_stime),
            usage.ru_maxrss};
}

double median(const std::vector<Sample>& samples, double Sample::* metric) {
    std::vector<double> times;
    for (const auto& sample : samples) times.push_back(sample.*metric);
    std::sort(times.begin(), times.end());
    return (times[(times.size() - 1) / 2] + times[times.size() / 2]) / 2;
}

void report(const char* name, const std::vector<Sample>& samples) {
    long peak = 0;
    for (const auto& sample : samples) peak = std::max(peak, sample.max_rss);
#ifdef __APPLE__
    double mib = peak / (1024.0 * 1024.0); // bytes
#else
    double mib = peak / 1024.0; // Linux reports KiB
#endif
    std::cout << std::left << std::setw(12) << name << std::right << std::fixed << std::setprecision(2)
              << std::setw(14) << median(samples, &Sample::wall) << std::setw(14)
              << median(samples, &Sample::user) << std::setw(14) << median(samples, &Sample::system)
              << std::setw(16) << mib << '\n';
}
} // namespace

int main(int argc, char** argv) try {
    const bool cleanup = argc > 1 && std::string_view(argv[1]) == "--cleanup";
    if (cleanup) {
        --argc;
        ++argv;
    }
    if (argc < 3 || argc > 5) {
        std::cerr << "Usage: bench [--cleanup] RINGLET DIRECTORY [ROUNDS [OLD_RINGLET]]\n";
        return 2;
    }
    unsigned rounds = 7;
    if (argc >= 4) {
        std::string_view s(argv[3]);
        auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), rounds);
        if (ec != std::errc{} || end != s.data() + s.size() || !rounds)
            throw std::invalid_argument("rounds must be a positive integer");
    }
    auto path = std::filesystem::canonical(argv[2]);
    if (!std::filesystem::is_directory(path)) throw std::invalid_argument("expected a directory");
    bool compare = argc == 5;
    auto task = cleanup ? Task::cleanup : Task::summary;
    const char* programs[] = {argv[1], "/usr/bin/du", compare ? argv[4] : nullptr};
    if (compare) {
        // Use the untimed warmup to check the full summary byte for byte.
        std::string current, previous;
        run(programs[0], path.c_str(), task, &current);
        run(programs[2], path.c_str(), task, &previous);
        if (current.empty() || current != previous)
            throw std::runtime_error("new and old JSON reports differ or are empty, "
                                     "benchmark aborted. Check for file changes or scan differences.");
        std::cout << "New and old JSON " << (cleanup ? "cleanup reports" : "summaries")
                  << " match exactly.\n";
    } else {
        run(programs[0], path.c_str(), task);
    }
    if (!cleanup) run(programs[1], path.c_str(), Task::du);

    std::vector<Sample> samples[3];
    // Rotate first position every round and reverse direction every three.
    // Each six-round block covers all permutations once.
    constexpr int order[][3] = {{0, 1, 2}, {1, 2, 0}, {2, 0, 1}, {0, 2, 1}, {1, 0, 2}, {2, 1, 0}};
    for (unsigned round = 0; round < rounds; ++round) {
        if (cleanup) {
            // du doesn't provide cleanup rankings. Alternate the two builds.
            for (int i = 0; i < (compare ? 2 : 1); ++i) {
                int index = compare && (round + i) % 2 ? 2 : 0;
                samples[index].push_back(run(programs[index], path.c_str(), task));
            }
            continue;
        }
        for (int i = 0; i < (compare ? 3 : 2); ++i) {
            int index = compare ? order[round % 6][i] : int((round + i) % 2);
            samples[index].push_back(run(programs[index], path.c_str(), index == 1 ? Task::du : task));
        }
    }
    std::cout << rounds << " measured rounds after warmup. Times are medians in milliseconds.\n"
              << "Program               Wall          User        System    Peak RSS MiB\n";
    report(compare ? "ringlet-new" : "ringlet", samples[0]);
    if (compare) report("ringlet-old", samples[2]);
    if (!cleanup) report("du -sk", samples[1]);
} catch (const std::exception& e) {
    std::cerr << "bench: " << e.what() << '\n';
    return 1;
}

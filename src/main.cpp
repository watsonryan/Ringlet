#include "cleanup.hpp"
#include "duplicates.hpp"
#include "growth.hpp"
#include "inline_image.hpp"
#include "report.hpp"
#include "snapshot.hpp"
#include "text.hpp"
#include <charconv>
#include <chrono>
#include <clocale>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

using namespace ringlet;
using namespace std;

static constexpr auto help = R"(ringlet  ·  explore disk usage in your terminal

Usage: ringlet [options] [DIRECTORY]

Read-only disk analyzer. Run without flags to review cleanup candidates.
Piping produces a size report.
      --quick         Scan common cleanup locations (default root $HOME)
      --timings       Print first-result and scan times to stderr
      --nerd-font     Use Nerd Font icons (toggle with N in the browser)
      --no-nerd-font  Disable icons, overriding RINGLET_NERD_FONT=1
  -c, --cleanup       Report ranked cleanup candidates with reasons
      --grouped       Group cleanup items by category and project
      --snapshot      Write a binary scan to stdout (redirect to a file)
      --compare FILE  Compare a fresh scan against a saved snapshot
      --ignore PATH   Hide suggestions for PATH under the scan root (repeatable)
      --duplicates    Read candidate files and verify duplicate content
      --min-size N    Minimum logical bytes with --duplicates (default 1)
      --min-age DAYS  Only report cleanup candidates unchanged for DAYS
      --explore       Start with folders and sizes side by side with the map
      --map           Start with the expanded map on supported terminals
      --treemap       Start with a rectangular area map
      --flame         Start with a flame graph of folder sizes
      --graphics      Force iTerm2 inline images and color
      --no-graphics   Use a full-width list with size bars
  -t, --text          Print a size-ranked report
  -j, --json          Output JSON with byte counts and absolute paths
  -d, --depth N       Report N levels (default 1, 0 for totals, max 64)
  -n, --limit N       Report up to N items per folder (default 20, 0 for all)
  -f, --largest       Report largest files recursively
      --jobs N        Concurrent directory readers (1-32, 0 for automatic)
  -a, --apparent      Count file lengths instead of allocated blocks
  -x, --exclude GLOB  Skip matching names anywhere (repeatable, quote globs)
      --cross-mounts  Traverse mounted filesystems
      --no-mouse      Leave terminal mouse selection enabled
      --color         Show the color map even with NO_COLOR set
      --no-color      Use the list without the color map
  -h, --help          Show this help
      --version       Show version

Examples:
  ringlet --quick
  ringlet ~/Downloads
  ringlet --cleanup -n 15 ~
  ringlet --snapshot ~/Projects > ~/projects.ringlet
  ringlet --compare ~/projects.ringlet ~/Projects
  ringlet --json --depth 2 --exclude '.git' .
)";

static void duplicate_report(const Tree& t, const Options& o, uint64_t minimum) {
    DuplicateOptions options;
    options.min_size = minimum;
    auto result = find_duplicates(t, options);
    size_t shown = o.limit ? min(size_t(o.limit), result.groups.size()) : result.groups.size();
    if (o.json) cout << '{';
    write_scope(t, o.json, cout);
    if (o.json)
        cout << "\"root\":" << json_string(t.root) << ",\"skipped\":" << t.skipped
             << ",\"unverified\":" << result.skipped << ",\"count\":" << result.groups.size()
             << ",\"groups\":[";
    else
        cout << clean(t.root) << "   " << number(result.groups.size()) << " duplicate groups   "
             << number(result.skipped) << " unverified   " << number(t.skipped) << " scan errors\n"
             << "Extra logical bytes can overstate reclaimable space on shared storage.\n";
    for (size_t i = 0; i < shown; ++i) {
        const auto& g = result.groups[i];
        if (o.json)
            cout << (i ? "," : "") << "{\"bytes\":" << g.size << ",\"extra_bytes\":" << g.extra_bytes()
                 << ",\"paths\":[";
        else
            cout << "\n"
                 << g.files.size() << " copies  ·  " << bytes(g.size) << " each  ·  "
                 << bytes(g.extra_bytes()) << " extra\n";
        for (size_t j = 0; j < g.files.size(); ++j) {
            auto path = t.path(g.files[j]);
            if (o.json)
                cout << (j ? "," : "") << json_string(path);
            else
                cout << "  " << clean(path) << "\n";
        }
        if (o.json) cout << "]}";
    }
    if (o.json) cout << "]}\n";
}

int main(int argc, char** argv) {
    setlocale(LC_CTYPE, "");
    if (MB_CUR_MAX == 1 && !setlocale(LC_CTYPE, "C.UTF-8")) setlocale(LC_CTYPE, "en_US.UTF-8");
    try {
        Options o;
        if (auto flag = getenv("RINGLET_NERD_FONT")) o.nerd_font = string_view(flag) == "1";
#ifdef RINGLET_HAS_GRAPHICS
        o.graphics = iterm_supported();
#endif
        unsigned min_age = 0;
        bool snapshot = false, grouped = false, duplicates = false, minimum_set = false;
        uint64_t minimum = 1;
        if (const char* v = getenv("NO_COLOR"); v && *v) o.color = false;
        bool positional = false, path_set = false, report_flags = false, depth_set = false,
             cleanup = false;
        string path = ".", compare_file;
        for (int i = 1; i < argc; ++i) {
            string k = argv[i];
            auto value = [&]() -> string {
                if (++i >= argc) throw invalid_argument(k + " needs a value");
                return argv[i];
            };
            auto numeric = [&] {
                string s = value();
                unsigned n;
                auto r = from_chars(s.data(), s.data() + s.size(), n);
                if (r.ec != errc{} || r.ptr != s.data() + s.size())
                    throw invalid_argument(k + " needs a nonnegative integer");
                return n;
            };
            if (positional || k.empty() || k[0] != '-') {
                if (path_set) throw invalid_argument("supply one directory at a time");
                path = k;
                path_set = true;
            } else if (k == "--")
                positional = true;
            else if (k == "--help" || k == "-h") {
                cout << help;
                return 0;
            } else if (k == "--version") {
                cout << "ringlet " RINGLET_VERSION "\n";
                return 0;
            } else if (k == "--quick")
                o.scan.quick = true;
            else if (k == "--timings")
                o.timings = true;
            else if (k == "--nerd-font")
                o.nerd_font = true;
            else if (k == "--no-nerd-font")
                o.nerd_font = false;
            else if (k == "--cleanup" || k == "-c")
                cleanup = true;
            else if (k == "--grouped")
                grouped = cleanup = true;
            else if (k == "--snapshot")
                snapshot = true;
            else if (k == "--compare") {
                if (!compare_file.empty()) throw invalid_argument("supply one snapshot to --compare");
                compare_file = value();
                if (compare_file.empty()) throw invalid_argument("--compare requires a snapshot file");
            } else if (k == "--ignore") {
                auto name = value();
                if (name.empty()) throw invalid_argument("--ignore requires a path");
                o.dismissed.push_back(name);
            } else if (k == "--duplicates")
                duplicates = true;
            else if (k == "--min-size") {
                auto arg = value();
                auto end = arg.data() + arg.size();
                auto result = from_chars(arg.data(), end, minimum);
                if (result.ec != errc{} || result.ptr != end || !minimum)
                    throw invalid_argument("--min-size expects positive bytes");
                minimum_set = true;
            } else if (k == "--min-age") {
                cleanup = true;
                min_age = numeric();
            } else if (k == "--map" || k == "--treemap" || k == "--flame") {
                o.style = k == "--treemap" ? MapStyle::treemap
                          : k == "--flame" ? MapStyle::flame
                                           : MapStyle::sunburst;
                o.explore = o.expanded = true;
            } else if (k == "--explore")
                o.explore = true;
            else if (k == "--text" || k == "-t")
                o.text = true;
            else if (k == "--json" || k == "-j")
                o.json = true;
            else if (k == "--largest" || k == "-f")
                o.largest = true;
            else if (k == "--jobs")
                o.scan.jobs = numeric();
            else if (k == "--limit" || k == "-n") {
                report_flags = true;
                o.limit = numeric();
            } else if (k == "--depth" || k == "-d") {
                report_flags = true;
                o.depth = numeric();
                depth_set = true;
            } else if (k == "--apparent" || k == "-a")
                o.scan.apparent = true;
            else if (k == "--exclude" || k == "-x")
                o.scan.exclude.push_back(value());
            else if (k == "--cross-mounts")
                o.scan.cross_mounts = true;
            else if (k == "--no-graphics")
                o.graphics = false;
            else if (k == "--graphics") {
#ifdef RINGLET_HAS_GRAPHICS
                o.graphics = o.color = true;
#else
                throw invalid_argument("This build lacks PNG support. Rebuild with graphics enabled.");
#endif
            } else if (k == "--no-mouse")
                o.mouse = false;
            else if (k == "--color")
                o.color = true;
            else if (k == "--no-color")
                o.color = false;
            else
                throw invalid_argument("unknown option " + k + " (try --help)");
        }
        if (snapshot && (o.text || o.json || report_flags || !compare_file.empty()))
            throw invalid_argument("use --snapshot separately from --compare or report options");
        if ((snapshot || !compare_file.empty()) &&
            (cleanup || o.largest || o.explore || duplicates || depth_set))
            throw invalid_argument("snapshot and comparison modes cannot be combined with other views");
        if (snapshot && isatty(STDOUT_FILENO))
            throw invalid_argument(
                "redirect binary output to a file, e.g. ringlet --snapshot . > ../before.ringlet");
        if (minimum_set && !duplicates) throw invalid_argument("--min-size requires --duplicates");
        if (duplicates && (cleanup || depth_set || o.largest))
            throw invalid_argument(
                "choose --duplicates separately from --cleanup, --depth or --largest");
        if (o.scan.jobs > 32) throw invalid_argument("--jobs expects a number from 0 to 32");
        if (o.json && o.text) throw invalid_argument("choose --json or --text");
        if (cleanup && (o.largest || depth_set))
            throw invalid_argument(
                "--cleanup ranks the entire tree and cannot be combined with --depth or --largest");
        if (o.largest && depth_set) throw invalid_argument("--largest and --depth cannot be combined");
        if (o.depth > 64) throw invalid_argument("maximum report depth is 64");
        auto term = getenv("TERM");
        bool interactive = !snapshot && !duplicates && !cleanup && !o.text && !o.json && !o.largest &&
                           !report_flags && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) &&
                           (!term || string_view(term) != "dumb");
        if (!interactive && o.explore)
            throw invalid_argument("folder and map views require the interactive browser");
        if (o.scan.quick && !path_set) {
            const char* home = getenv("HOME");
            if (!home || !*home) throw invalid_argument("--quick needs a directory when HOME is unset");
            path = home;
        }
        auto root = filesystem::canonical(path).string();
        for (auto& name : o.dismissed) {
            auto full = filesystem::weakly_canonical(filesystem::path(root) / name);
            if (full != full.root_path() && !full.has_filename()) full = full.parent_path();
            name = full.string();
        }
        using Clock = chrono::steady_clock;
        auto start = Clock::now();
        Tree previous;
        if (!compare_file.empty()) {
            ifstream in(compare_file, ios::binary);
            if (!in) throw runtime_error("Cannot open snapshot " + compare_file);
            previous = read_snapshot(in, root, o.scan);
        }
        if (interactive) return browse(root, o, std::move(previous));
        if (!previous.nodes.empty()) o.scan.previous = &previous;
        auto tree = scan(root, o.scan);
        auto done = Clock::now();
        if (snapshot)
            write_snapshot(tree, o.scan, cout);
        else if (!previous.nodes.empty())
            growth_report(previous, tree, o.limit, o.scan.apparent, o.json, cout);
        else if (duplicates)
            duplicate_report(tree, o, minimum);
        else if (grouped)
            grouped_cleanup_report(tree, o.scan.apparent, o.limit, min_age, o.json, cout, o.dismissed);
        else if (cleanup)
            cleanup_report(tree, o.scan.apparent, o.limit, min_age, o.json, cout, o.dismissed);
        else
            report(tree, o, cout);
        if (!cout.flush()) return 1;
        // Reports are emitted after scanning. Include ranking and output in this latency.
        if (o.timings)
            cerr << "first_result_ms=" << chrono::duration<double, milli>(Clock::now() - start).count()
                 << " scan_ms=" << chrono::duration<double, milli>(done - start).count() << "\n";
        return 0;
    } catch (const exception& e) {
        cerr << "ringlet: " << clean(e.what()) << '\n';
        return 1;
    }
}

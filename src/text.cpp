#include "text.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace ringlet {
using namespace std;

namespace {
struct Glyph {
    string_view text;
    wchar_t code;
    int cells;
};

Glyph next(string_view& s) {
    mbstate_t state{};
    wchar_t wc;
    size_t len = mbrtowc(&wc, s.data(), s.size(), &state);
    if (len == size_t(-1) || len == size_t(-2)) {
        s.remove_prefix(1);
        return {"�", 0xfffd, 1};
    }
    auto text = s.substr(0, max(len, size_t(1)));
    s.remove_prefix(text.size());
    return {text, wc, max(0, wcwidth(wc))};
}
} // namespace

string nerd_icon(string_view name, bool directory) {
    if (directory) {
        if (name == "Downloads") return "\uf019 ";
        if (name == ".git") return "\uf1d3 ";
        if (name == ".cache" || name == "Caches" || name == "cache") return "\uf1c0 ";
        if (name.starts_with("build") || name == "DerivedData" || name == "target") return "\uf085 ";
        if (name == "node_modules" || name == ".venv") return "\uf187 ";
        if (name == "src" || name == "code") return "\uf121 ";
        return "\uf07b ";
    }
    auto dot = name.rfind('.');
    if (dot == string_view::npos) return "\uf15b ";
    string ext(name.substr(dot + 1));
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (ext == "zip" || ext == "gz" || ext == "tar" || ext == "xz" || ext == "7z" || ext == "zst")
        return "\uf1c6 ";
    if (ext == "dmg" || ext == "iso") return "\uf0a0 ";
    if (ext == "pdf") return "\uf1c1 ";
    if (ext == "png" || ext == "jpg" || ext == "gif" || ext == "heic" || ext == "svg") return "\uf1c5 ";
    if (ext == "mov" || ext == "mp4" || ext == "mkv") return "\uf1c8 ";
    if (ext == "cpp" || ext == "h" || ext == "hpp" || ext == "py" || ext == "rs" || ext == "js" ||
        ext == "go" || ext == "c")
        return "\uf1c9 ";
    return "\uf15b ";
}

string clean(string_view s) {
    string result;
    while (!s.empty()) {
        auto g = next(s);
        auto c = g.code;
        if (c < 32 || (c >= 127 && c < 160) || (c >= 0x2028 && c <= 0x202e) ||
            (c >= 0x2066 && c <= 0x2069))
            result += "?";
        else
            result += g.text;
    }
    return result;
}

string json_string(string_view s) {
    string result = "\"";
    while (!s.empty()) {
        auto g = next(s);
        if (g.code < 32) {
            char buf[8];
            snprintf(buf, sizeof(buf), "\\u%04x", unsigned(g.code));
            result += buf;
        } else {
            if (g.code == '"' || g.code == '\\') result += '\\';
            result += g.text;
        }
    }
    return result + "\"";
}

int width(string_view s) {
    int w = 0;
    while (!s.empty()) w += next(s).cells;
    return w;
}

string fit(string_view s, int columns, bool tail) {
    if (columns <= 0) return {};
    int w = width(s);
    if (w <= columns) return string(s);
    if (tail) {
        while (!s.empty() && w >= columns) w -= next(s).cells;
        return "…" + string(s);
    }
    string out;
    while (!s.empty()) {
        auto g = next(s);
        if ((columns -= g.cells) < 1) break;
        out += g.text;
    }
    return out + "…";
}

// Wrap without dropping any characters or rescanning the rest of a long command.
void wrap_lines(vector<string>& lines, string_view text, int columns) {
    int used = 0;
    lines.emplace_back();
    while (!text.empty()) {
        auto g = next(text);
        if (used && used + g.cells > columns) {
            lines.emplace_back();
            used = 0;
        }
        lines.back().append(g.text);
        used += g.cells;
    }
}

string pad(string_view s, int columns, bool right) {
    auto out = fit(s, columns);
    string space(max(0, columns - width(out)), ' ');
    return right ? space + out : out + space;
}

string bytes(uint64_t n) {
    if (n < 1024) return to_string(n) + " B";
    const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    double scaled = double(n);
    int i = 0;
    while (scaled >= 1024 && i < 6) {
        scaled /= 1024;
        ++i;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), scaled >= 100 ? "%.0f %s" : "%.1f %s", scaled, units[i]);
    return buf;
}
string number(uint64_t n) {
    auto s = to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(i, ",");
    return s;
}
string percent(uint64_t n, uint64_t total) {
    if (!total || !n) return "0%";
    if (n == total) return "100%";
    double p = 100.0 * double(n) / total;
    if (p < 0.1) return "<0.1%";
    char buf[32];
    snprintf(buf, sizeof(buf), "%.1f%%", p);
    return buf;
}
string repeat(string_view s, int n) {
    string result;
    for (int i = 0; i < n; ++i) result += s;
    return result;
}
string bar(uint64_t n, uint64_t total, int columns) {
    int active = total && n ? clamp(int(lround(double(n) / total * columns)), 1, columns) : 0;
    return repeat("━", active) + repeat("·", columns - active);
}
} // namespace ringlet

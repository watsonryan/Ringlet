#include "snapshot.hpp"
#include <istream>
#include <ostream>
#include <set>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace ringlet {
namespace {
// Version 1 uses unsigned base-128 integers (least significant group first)
// and raw, length-prefixed POSIX names. Each parent precedes its children.
// A group of siblings shares one parent ID and count, preserving scan order.
constexpr std::string_view magic = "RINGLET\1";

struct Checksum {
    // FNV-1a detects accidental damage. Validate all lengths and indices separately.
    uint64_t value = 14695981039346656037ULL;
    void add(unsigned char c) { value = (value ^ c) * 1099511628211ULL; }
};

class Output {
    std::ostream& stream;
    char buffer[65536];
    size_t used = 0;
    Checksum checksum;

    void flush() {
        if (!stream.write(buffer, used)) throw std::runtime_error("Cannot write snapshot");
        used = 0;
    }

  public:
    explicit Output(std::ostream& out) : stream(out) {}
    void byte(unsigned char c) {
        checksum.add(c);
        buffer[used++] = static_cast<char>(c);
        if (used == sizeof buffer) flush();
    }
    void number(uint64_t n) {
        while (n >= 128) {
            byte((n & 127) | 128);
            n >>= 7;
        }
        byte(n);
    }
    void text(std::string_view s) {
        number(s.size());
        for (auto c : s) byte(c);
    }
    void finish() {
        number(checksum.value);
        flush();
        if (!stream.flush()) throw std::runtime_error("Cannot flush snapshot");
    }
};

class Input {
    std::streambuf& stream;
    Checksum checksum;

  public:
    explicit Input(std::streambuf& in) : stream(in) {}
    unsigned char byte() {
        const auto c = stream.sbumpc();
        if (c == std::char_traits<char>::eof()) throw std::runtime_error("Truncated snapshot");
        checksum.add(c);
        return static_cast<unsigned char>(c);
    }
    uint64_t number() {
        uint64_t value = 0;
        for (unsigned shift = 0;; shift += 7) {
            auto c = byte();
            if ((shift == 63 && c > 1) || (shift && !c))
                throw std::runtime_error("Invalid snapshot integer");
            value |= uint64_t(c & 127) << shift;
            if (!(c & 128)) return value;
        }
    }
    bool matches(std::string_view expected) {
        if (number() != expected.size()) return false;
        for (unsigned char c : expected)
            if (byte() != c) return false;
        return true;
    }
    void finish() {
        auto expected = checksum.value;
        if (number() != expected) throw std::runtime_error("Snapshot checksum mismatch");
        if (stream.sgetc() != std::char_traits<char>::eof())
            throw std::runtime_error("Trailing data after snapshot");
    }
};

unsigned flags(const ScanOptions& o) {
    return unsigned(o.quick) | (unsigned(o.apparent) << 1) | (unsigned(o.cross_mounts) << 2);
}

std::set<std::string_view> exclusions(const ScanOptions& o) {
    return {o.exclude.begin(), o.exclude.end()};
}

void read_name(Input& in, Tree& t, Node& node, uint64_t length) {
    if (!length || length >= Tree::page_size) throw std::runtime_error("Invalid snapshot name length");
    if (t.names.size() + length + 1 > Tree::page_size) {
        if (t.full_pages.size() == UINT32_MAX / Tree::page_size)
            throw std::runtime_error("Snapshot exceeds filename storage limit");
        t.full_pages.push_back(std::move(t.names));
        t.names = {};
        t.names.reserve(Tree::page_size);
    }
    auto offset = t.names.size();
    node.name = static_cast<uint32_t>(t.full_pages.size() * Tree::page_size + offset);
    for (size_t i = 0; i < length; ++i) {
        auto c = in.byte();
        if (!c || c == '/') throw std::runtime_error("Invalid snapshot filename");
        t.names.push_back(static_cast<char>(c));
    }
    t.names.push_back(0);
    std::string_view name(t.names.data() + offset, length);
    if (name == "." || name == "..") throw std::runtime_error("Invalid snapshot filename");
}
} // namespace

void write_snapshot(const Tree& tree, const ScanOptions& options, std::ostream& stream) {
    if (tree.nodes.empty() || tree.scanned_at < 0 || tree.quick != options.quick)
        throw std::runtime_error("Invalid scan for snapshot");
    Output out(stream);
    for (auto c : magic) out.byte(c);
    out.byte(flags(options));
    out.text(tree.root);
    auto patterns = exclusions(options);
    out.number(patterns.size());
    for (auto p : patterns) out.text(p);
    out.number(tree.scanned_at);
    for (auto n : {tree.skipped, tree.links, tree.duplicates, tree.mounts, tree.excluded, tree.special,
                   tree.pruned, tree.entries_seen})
        out.number(n);
    out.number(tree.nodes.size());
    out.byte(tree.nodes.front().incomplete);
    out.number(tree.nodes.front().size);
    for (size_t i = 1; i < tree.nodes.size();) {
        auto parent = tree.nodes[i].parent;
        const auto& dir = tree.nodes.at(parent);
        if (dir.first != i || !dir.count || dir.count > tree.nodes.size() - i)
            throw std::runtime_error("Invalid sibling range in scan");
        out.number(parent);
        out.number(dir.count);
        auto end = i + dir.count;
        for (; i < end; ++i) {
            const auto& node = tree.nodes[i];
            auto name = tree.name(i);
            out.number((name.size() << 2) | (node.incomplete << 1) | node.is_dir);
            out.number(node.size);
            for (auto c : name) out.byte(c);
        }
    }
    out.finish();
}

Tree read_snapshot(std::istream& stream, const std::string& root, const ScanOptions& options) {
    if (!stream) throw std::runtime_error("Cannot read snapshot");
    Input in(*stream.rdbuf());
    for (unsigned char c : magic)
        if (in.byte() != c) throw std::runtime_error("Invalid or unsupported Ringlet snapshot");
    if (in.byte() != flags(options))
        throw std::runtime_error(
            "Snapshot settings differ. Match --quick, --apparent and --cross-mounts");
    if (!in.matches(root)) throw std::runtime_error("Snapshot root does not match this directory");
    auto patterns = exclusions(options);
    constexpr auto mismatch = "Snapshot exclusions differ. Match the --exclude patterns";
    if (in.number() != patterns.size()) throw std::runtime_error(mismatch);
    for (auto pattern : patterns)
        if (!in.matches(pattern)) throw std::runtime_error(mismatch);
    Tree tree;
    tree.root = root;
    tree.quick = options.quick;
    auto timestamp = in.number();
    if (timestamp > INT64_MAX) throw std::runtime_error("Invalid snapshot timestamp");
    tree.scanned_at = static_cast<int64_t>(timestamp);
    for (auto field : {&tree.skipped, &tree.links, &tree.duplicates, &tree.mounts, &tree.excluded,
                       &tree.special, &tree.pruned, &tree.entries_seen})
        *field = in.number();
    auto total = in.number();
    auto incomplete = in.byte();
    if (!total || total > UINT32_MAX || incomplete > 1)
        throw std::runtime_error("Invalid snapshot root");
    const auto base = root == "/" ? root : root.substr(root.rfind('/') + 1);
    tree.names.reserve(Tree::page_size);
    tree.names.assign(base.c_str(), base.c_str() + base.size() + 1);
    auto& top = tree.nodes.emplace_back();
    top.is_dir = true;
    top.incomplete = incomplete;
    top.size = in.number();

    // Never reserve by an untrusted count. Grow only as records arrive, keeping
    // the same fixed name pages as the scanner so views remain stable.
    while (tree.nodes.size() < total) {
        auto parent = in.number(), count = in.number();
        if (parent >= tree.nodes.size() || !count || count > total - tree.nodes.size())
            throw std::runtime_error("Invalid snapshot sibling range");
        auto& dir = tree.nodes[parent];
        if (!dir.is_dir || dir.count) throw std::runtime_error("Invalid snapshot parent");
        dir.first = static_cast<Id>(tree.nodes.size());
        dir.count = static_cast<Id>(count);
        uint64_t remaining = dir.size;
        std::unordered_set<std::string_view> seen;
        for (Id i = 0; i < count; ++i) {
            auto tag = in.number();
            auto& node = tree.nodes.emplace_back();
            node.parent = static_cast<Id>(parent);
            node.is_dir = tag & 1;
            node.incomplete = tag & 2;
            node.files = !node.is_dir;
            node.size = in.number();
            if (node.size > remaining || (node.incomplete && !dir.incomplete))
                throw std::runtime_error("Inconsistent snapshot totals");
            remaining -= node.size;
            read_name(in, tree, node, tag >> 2);
            if (count > 1 && !seen.insert(tree.name(dir.first + i)).second)
                throw std::runtime_error("Duplicate snapshot filename");
        }
        if (options.apparent && remaining) throw std::runtime_error("Inconsistent snapshot totals");
    }
    in.finish();
    for (size_t i = tree.nodes.size(); i-- > 0;) {
        const auto& child = tree.nodes[i];
        if (options.apparent && child.is_dir && !child.count && child.size)
            throw std::runtime_error("Inconsistent snapshot totals");
        if (i) {
            auto& dir = tree.nodes[child.parent];
            dir.files += child.files;
            dir.dirs += child.dirs + child.is_dir;
        }
    }
    return tree;
}
} // namespace ringlet

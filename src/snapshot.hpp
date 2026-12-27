#pragma once
#include "scan.hpp"
#include <iosfwd>

namespace ringlet {
// A snapshot is a size history for comparison. It contains no file identities
// or contents and cannot be used in place of a current scan for file operations.
void write_snapshot(const Tree&, const ScanOptions&, std::ostream&);
Tree read_snapshot(std::istream&, const std::string& root, const ScanOptions&);
} // namespace ringlet

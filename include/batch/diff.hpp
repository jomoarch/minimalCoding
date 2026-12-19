#ifndef BATCH_DIFF_HPP
#define BATCH_DIFF_HPP

#include "batch/export.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace coding {
namespace batch {

// Line-level diff used by the batch kernel and by the WA display tool.
// It is deliberately free of any UI or process concerns.

struct DiffLine {
  enum class Kind { Same, Ans, Out };
  Kind kind{Kind::Same};
  std::size_t ans_line{0};
  std::size_t out_line{0};
  std::string text;
};

struct Diff {
  std::vector<DiffLine> lines;
  std::vector<std::size_t> hunks; // the started index of each diff
  std::size_t changed_lines{0};
  bool identical{true};
  bool truncated{false};
};

BATCH_DIFF_API Diff compute_diff(const std::string &expected,
                                 const std::string &actual);

} // namespace batch
} // namespace coding

#endif // BATCH_DIFF_HPP

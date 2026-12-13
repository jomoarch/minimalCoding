#include "batch/kernel.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace coding {
namespace batch {

namespace {

std::vector<std::string> split_lines(const std::string &text) {
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t nl = text.find('\n', begin);
    const std::size_t end = nl == std::string::npos ? text.size() : nl;
    std::string line = text.substr(begin, end - begin);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    lines.push_back(std::move(line));
    if (nl == std::string::npos)
      break;
    begin = nl + 1;
  }
  if (!lines.empty() && lines.back().empty() && !text.empty() &&
      text.back() == '\n')
    lines.pop_back();
  return lines;
}

std::size_t find_ahead(const std::vector<std::string> &lines, std::size_t from,
                       const std::string &target, std::size_t window) {
  const std::size_t stop = std::min(lines.size(), from + window);
  for (std::size_t i = from; i < stop; ++i)
    if (lines[i] == target)
      return i - from + 1;
  return 0;
}

} // namespace

Diff compute_diff(const std::string &expected, const std::string &actual) {
  Diff diff;
  const std::vector<std::string> a = split_lines(expected);
  const std::vector<std::string> b = split_lines(actual);
  constexpr std::size_t kWindow = 64;
  constexpr std::size_t kMaxLines = 400000;

  std::size_t i = 0;
  std::size_t j = 0;
  while ((i < a.size() || j < b.size()) && diff.lines.size() < kMaxLines) {
    if (i < a.size() && j < b.size() && a[i] == b[j]) {
      DiffLine line;
      line.kind = DiffLine::Kind::Same;
      line.ans_line = i + 1;
      line.out_line = j + 1;
      line.text = a[i];
      diff.lines.push_back(std::move(line));
      ++i;
      ++j;
      continue;
    }
    const std::size_t skip_a =
        j < b.size() ? find_ahead(a, i + 1, b[j], kWindow) : 0;
    const std::size_t skip_b =
        i < a.size() ? find_ahead(b, j + 1, a[i], kWindow) : 0;
    if (skip_a != 0 && (skip_b == 0 || skip_a <= skip_b)) {
      for (std::size_t k = 0; k < skip_a; ++k) {
        DiffLine line;
        line.kind = DiffLine::Kind::Ans;
        line.ans_line = i + k + 1;
        line.text = a[i + k];
        diff.lines.push_back(std::move(line));
      }
      i += skip_a;
    } else if (skip_b != 0) {
      for (std::size_t k = 0; k < skip_b; ++k) {
        DiffLine line;
        line.kind = DiffLine::Kind::Out;
        line.out_line = j + k + 1;
        line.text = b[j + k];
        diff.lines.push_back(std::move(line));
      }
      j += skip_b;
    } else if (i < a.size() && j < b.size()) {
      DiffLine ans;
      ans.kind = DiffLine::Kind::Ans;
      ans.ans_line = i + 1;
      ans.text = a[i];
      diff.lines.push_back(std::move(ans));
      DiffLine out;
      out.kind = DiffLine::Kind::Out;
      out.out_line = j + 1;
      out.text = b[j];
      diff.lines.push_back(std::move(out));
      ++i;
      ++j;
    } else if (i < a.size()) {
      DiffLine line;
      line.kind = DiffLine::Kind::Ans;
      line.ans_line = i + 1;
      line.text = a[i];
      diff.lines.push_back(std::move(line));
      ++i;
    } else {
      DiffLine line;
      line.kind = DiffLine::Kind::Out;
      line.out_line = j + 1;
      line.text = b[j];
      diff.lines.push_back(std::move(line));
      ++j;
    }
  }
  diff.truncated = i < a.size() || j < b.size();

  bool in_hunk = false;
  for (std::size_t k = 0; k < diff.lines.size(); ++k) {
    const bool changed = diff.lines[k].kind != DiffLine::Kind::Same;
    if (!changed) {
      in_hunk = false;
      continue;
    }
    ++diff.changed_lines;
    if (!in_hunk) {
      diff.hunks.push_back(k);
      in_hunk = true;
    }
  }
  diff.identical = diff.changed_lines == 0;
  return diff;
}

} // namespace batch
} // namespace coding

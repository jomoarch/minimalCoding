#ifndef BATCH_WA_VIEW_HPP
#define BATCH_WA_VIEW_HPP

// Display preprocessing for a WA case.
//
// This file is intentionally independent of Kernel and of FTXUI:
//   prepare(expected, actual)  -> immutable Document (line diff + changes)
//   render(document, window)   -> a fixed window of styled rows
//
// The UI only consumes Document/View; scrolling, focus (Tab), terminal
// dimensions and colors are parameters of Window/View, not kernel state.
//
// Layout choice:
//   Short -- unified out/ans context; non-current lines are truncated to one
//            display row; no scrolling.
//   Long  -- left=.out / right=.ans token diff; context above/below; scroll.
//   Auto  -- fold the focused out/ans pair at the short width; if the folded
//            row count is greater than height - 4, use Long.
//
// Row::out is the short row's content and the long row's left side; Row::ans
// is only used by Long. Row::current marks the focused changed line.

#include "batch/diff.hpp"
#include "batch/export.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace coding {
namespace batch {
namespace wa {

enum class Style {
  Normal,
  Dim,
  Out,      // a complete program-output line
  Ans,      // a complete expected-output line
  OutToken, // a differing token from program output
  AnsToken  // a differing token from expected output
};

struct Span {
  std::string text;
  Style style{Style::Normal};
};

enum class RowKind { Context, Out, Ans, Both };

struct Row {
  RowKind kind{RowKind::Context};
  int out_line{0};
  int ans_line{0};
  bool current{false};
  // Short layout: content in `out`; long layout: left in `out`, right in `ans`.
  std::vector<Span> out;
  std::vector<Span> ans;
};

enum class Layout { Short, Long };

struct Window {
  int width{80};  // total terminal columns available to the body
  int height{20}; // total terminal rows available to the body
  int context{2}; // context lines on each side in long layout
  int focus{0};   // index into Document::changes
  int top{-1};    // requested first visible row; < 0 = center the focus
};

struct View {
  Layout layout{Layout::Short};
  bool scrollable{false};
  bool truncated{false};
  bool identical{false};
  int total_rows{0};
  int top{0};
  int focus_row{0};
  int line_width{0};
  int left_width{0};  // long content width, excluding line-number column
  int right_width{0}; // long content width, excluding line-number column
  int changed_count{0};
  int focus{0};
  std::vector<Row> rows; // all short rows; only the visible long window
};

struct Change {
  int diff_first{0};
  int diff_last{0};
  std::size_t out_line{0};
  std::size_t ans_line{0};
  bool has_out{false};
  bool has_ans{false};
  std::string out_text;
  std::string ans_text;
};

struct Document {
  std::vector<std::string> expected_lines;
  std::vector<std::string> actual_lines;
  Diff diff;
  std::vector<Change> changes;
  bool identical{true};
};

// Builds the immutable diff/change model. Call once per case.
BATCH_WA_API Document prepare(std::string_view expected,
                              std::string_view actual);

// Produces the fixed rows for the current focus/scroll window.
BATCH_WA_API View render(const Document &document, const Window &window);

} // namespace wa
} // namespace batch
} // namespace coding

#endif // BATCH_WA_VIEW_HPP

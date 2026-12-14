// Self-check for the WA display preprocessing tool.
#include "batch/wa_view.hpp"

#include <cstdio>
#include <string>

namespace {

using namespace coding::batch::wa;

int failures = 0;

void check(bool condition, const char *what) {
  if (!condition) {
    std::printf("[FAIL] %s\n", what);
    ++failures;
  } else {
    std::printf("[ ok ] %s\n", what);
  }
}

bool has_style(const std::vector<Span> &spans, Style style) {
  for (const Span &span : spans)
    if (span.style == style)
      return true;
  return false;
}

bool has_token_style(const View &view, Style style) {
  for (const Row &row : view.rows) {
    if (has_style(row.out, style) || has_style(row.ans, style))
      return true;
  }
  return false;
}

} // namespace

int main() {
  const std::string expected = "1 2 3\n"
                               "4 5 6\n"
                               "7 8 8\n"
                               "9 10\n";
  const std::string actual = "1 2 3\n"
                             "4 5 6\n"
                             "7 8 9\n"
                             "9 10\n";

  const Document doc = prepare(expected, actual);
  check(!doc.identical, "not identical");
  check(doc.changes.size() == 1, "one changed line");
  check(doc.changes[0].has_out && doc.changes[0].has_ans,
        "changed line has both sides");
  check(doc.changes[0].out_line == 3 && doc.changes[0].ans_line == 3,
        "changed line numbers");

  Window window;
  window.width = 60;
  window.height = 12;
  window.context = 2;
  window.focus = 0;
  const View short_view = render(doc, window);
  check(short_view.layout == Layout::Short, "short layout");
  check(!short_view.scrollable, "short not scrollable");
  check(short_view.changed_count == 1, "short changed count");
  check(short_view.focus_row >= 0 &&
            short_view.focus_row < static_cast<int>(short_view.rows.size()),
        "short focus row");
  check(has_token_style(short_view, Style::OutToken) &&
            has_token_style(short_view, Style::AnsToken),
        "short token highlights");
  check(short_view.line_width == 1, "short line width");

  // Two changed lines, focus the second.
  const Document multi = prepare("a\nb\nc\nd\n", "a\nX\nc\nY\n");
  check(multi.changes.size() == 2, "two change groups");
  Window multi_window;
  multi_window.width = 60;
  multi_window.height = 12;
  multi_window.focus = 1;
  const View multi_view = render(multi, multi_window);
  check(!multi_view.rows.empty(), "multi view rows");
  bool multi_focus_line = false;
  for (const Row &row : multi_view.rows) {
    if (row.current && row.out_line == 4)
      multi_focus_line = true;
  }
  check(multi_view.focus == 1 && multi_focus_line, "multi focus second change");

  // Long line: enough tokens that the focused line cannot fit in short mode.
  std::string long_expected;
  std::string long_actual;
  for (int i = 0; i < 80; ++i) {
    long_expected += "word" + std::to_string(i) + " ";
    long_actual += "word" + std::to_string(i == 0 ? 99 : i) + " ";
  }
  long_expected += "\n";
  long_actual += "\n";
  const Document long_doc = prepare(long_expected, long_actual);
  check(!long_doc.identical, "long not identical");

  Window long_window;
  long_window.width = 50;
  long_window.height = 12;
  long_window.context = 2;
  long_window.focus = 0;
  const View long_view = render(long_doc, long_window);
  check(long_view.layout == Layout::Long, "long layout");
  check(long_view.scrollable, "long scrollable");
  check(long_view.total_rows > static_cast<int>(long_view.rows.size()),
        "long total rows");
  check(long_view.left_width > 0 && long_view.right_width > 0,
        "long split widths");
  check(has_token_style(long_view, Style::OutToken) &&
            has_token_style(long_view, Style::AnsToken),
        "long token highlights");
  check(long_view.focus_row >= long_view.top &&
            long_view.focus_row <
                long_view.top + static_cast<int>(long_view.rows.size()),
        "long focus visible");

  Window scrolled = long_window;
  scrolled.top = 1;
  const View scrolled_view = render(long_doc, scrolled);
  check(scrolled_view.top == 1, "long scroll top");

  // Long line with context above and below.
  const std::string context_expected =
      "head1\nhead2\n" + long_expected + "tail1\ntail2\n";
  const std::string context_actual =
      "head1\nhead2\n" + long_actual + "tail1\ntail2\n";
  const Document context_doc = prepare(context_expected, context_actual);
  Window context_window;
  context_window.width = 50;
  context_window.height = 20;
  context_window.context = 2;
  context_window.top = -1;
  const View context_view = render(context_doc, context_window);
  check(context_view.layout == Layout::Long, "long context layout");
  check(context_view.focus_row == 2, "long context focus row");
  bool has_context = false;
  for (const Row &row : context_view.rows)
    if (row.kind == RowKind::Context)
      has_context = true;
  check(has_context, "long context rows");

  const Document same = prepare("a\nb\n", "a\nb\n");
  check(same.identical, "identical document");
  const View same_view = render(same, window);
  check(same_view.identical && same_view.rows.empty(), "identical view");

  if (failures != 0) {
    std::printf("[FAIL] %d checks failed\n", failures);
    return 1;
  }
  std::printf("[ ok ] all WA view checks passed\n");
  return 0;
}

#include "batch/wa_view.hpp"

#include "base/text.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <utility>

namespace coding {
namespace batch {
namespace wa {

namespace {

std::vector<std::string> split_lines(std::string_view text) {
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while (begin <= text.size()) {
    const std::size_t nl = text.find('\n', begin);
    const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
    std::string line(text.substr(begin, end - begin));
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    lines.push_back(std::move(line));
    if (nl == std::string_view::npos)
      break;
    begin = nl + 1;
  }
  if (!lines.empty() && lines.back().empty() && !text.empty() &&
      text.back() == '\n')
    lines.pop_back();
  return lines;
}

int digits_of(std::size_t value) {
  int digits = 1;
  while (value >= 10) {
    value /= 10;
    ++digits;
  }
  return digits;
}

int clamp_int(int value, int lo, int hi) {
  return std::max(lo, std::min(value, hi));
}

bool is_space_char(char c) {
  return std::isspace(static_cast<unsigned char>(c)) != 0;
}

void add_span(std::vector<Span> &spans, std::string text, Style style) {
  if (text.empty())
    return;
  if (!spans.empty() && spans.back().style == style) {
    spans.back().text += text;
    return;
  }
  spans.push_back({std::move(text), style});
}

std::vector<std::string> tokenize(std::string_view line) {
  std::vector<std::string> tokens;
  std::size_t i = 0;
  while (i < line.size()) {
    const bool space = is_space_char(line[i]);
    std::size_t j = i + 1;
    while (j < line.size() && is_space_char(line[j]) == space)
      ++j;
    tokens.emplace_back(line.substr(i, j - i));
    i = j;
  }
  return tokens;
}

// Matches equal tokens. The result flags are true for tokens that participate
// in the LCS. For very long lines we fall back to common prefix/suffix.
void match_tokens(const std::vector<std::string> &out,
                  const std::vector<std::string> &ans,
                  std::vector<char> &out_matched,
                  std::vector<char> &ans_matched) {
  out_matched.assign(out.size(), 0);
  ans_matched.assign(ans.size(), 0);

  const std::size_t n = out.size();
  const std::size_t m = ans.size();
  if (n == 0 || m == 0)
    return;

  constexpr std::size_t kLcsLimit = 200000;
  if (n * m > kLcsLimit) {
    std::size_t prefix = 0;
    while (prefix < n && prefix < m && out[prefix] == ans[prefix])
      ++prefix;
    std::size_t suffix = 0;
    while (suffix < n - prefix && suffix < m - prefix &&
           out[n - 1 - suffix] == ans[m - 1 - suffix])
      ++suffix;
    for (std::size_t i = 0; i < prefix; ++i) {
      out_matched[i] = 1;
      ans_matched[i] = 1;
    }
    for (std::size_t i = 0; i < suffix; ++i) {
      out_matched[n - 1 - i] = 1;
      ans_matched[m - 1 - i] = 1;
    }
    return;
  }

  std::vector<std::vector<int>> dp(n + 1, std::vector<int>(m + 1, 0));
  for (std::size_t i = 1; i <= n; ++i) {
    for (std::size_t j = 1; j <= m; ++j) {
      if (out[i - 1] == ans[j - 1])
        dp[i][j] = dp[i - 1][j - 1] + 1;
      else
        dp[i][j] = std::max(dp[i - 1][j], dp[i][j - 1]);
    }
  }

  std::size_t i = n;
  std::size_t j = m;
  while (i > 0 && j > 0) {
    if (out[i - 1] == ans[j - 1]) {
      out_matched[i - 1] = 1;
      ans_matched[j - 1] = 1;
      --i;
      --j;
    } else if (dp[i - 1][j] >= dp[i][j - 1]) {
      --i;
    } else {
      --j;
    }
  }
}

void token_diff(const std::string &out_line, const std::string &ans_line,
                Style out_base, Style out_token, Style ans_base,
                Style ans_token, std::vector<Span> &out_spans,
                std::vector<Span> &ans_spans) {
  const std::vector<std::string> out_tokens = tokenize(out_line);
  const std::vector<std::string> ans_tokens = tokenize(ans_line);
  std::vector<char> out_matched;
  std::vector<char> ans_matched;
  match_tokens(out_tokens, ans_tokens, out_matched, ans_matched);

  for (std::size_t i = 0; i < out_tokens.size(); ++i) {
    const bool space = is_space_char(out_tokens[i][0]);
    const Style style = out_matched[i] || space ? out_base : out_token;
    add_span(out_spans, out_tokens[i], style);
  }
  for (std::size_t i = 0; i < ans_tokens.size(); ++i) {
    const bool space = is_space_char(ans_tokens[i][0]);
    const Style style = ans_matched[i] || space ? ans_base : ans_token;
    add_span(ans_spans, ans_tokens[i], style);
  }
}

int tab_columns(int used) {
  constexpr int kTab = 4;
  return kTab - (used % kTab);
}

std::vector<std::vector<Span>> wrap_spans(const std::vector<Span> &spans,
                                          int width) {
  std::vector<std::vector<Span>> rows;
  std::vector<Span> current;
  int used = 0;
  width = std::max(1, width);

  auto flush = [&] {
    if (current.empty())
      current.push_back({"", Style::Normal});
    rows.push_back(std::move(current));
    current.clear();
    used = 0;
  };

  for (const Span &span : spans) {
    std::size_t i = 0;
    while (i < span.text.size()) {
      const char ch = span.text[i];
      if (ch == '\t') {
        int spaces = tab_columns(used);
        while (spaces-- > 0) {
          if (used + 1 > width && !current.empty())
            flush();
          add_span(current, " ", span.style);
          ++used;
        }
        ++i;
        continue;
      }

      const text::CharWidth measured = text::measure(span.text, i);
      if (measured.bytes == 0)
        break;
      const int columns = static_cast<int>(measured.columns);
      if (columns > 0 && used + columns > width && !current.empty())
        flush();

      add_span(current, span.text.substr(i, measured.bytes), span.style);
      used += std::max(0, columns);
      i += measured.bytes;
    }
  }

  if (!current.empty() || rows.empty())
    flush();
  return rows;
}

std::vector<Span> truncate_spans(const std::vector<Span> &spans, int width) {
  std::vector<Span> out;
  int used = 0;
  width = std::max(1, width);

  for (const Span &span : spans) {
    std::size_t i = 0;
    while (i < span.text.size()) {
      const char ch = span.text[i];
      if (ch == '\t') {
        const int spaces = tab_columns(used);
        if (used + spaces > width) {
          if (used < width)
            add_span(out, "…", Style::Dim);
          return out;
        }
        add_span(out, std::string(spaces, ' '), span.style);
        used += spaces;
        ++i;
        continue;
      }

      const text::CharWidth measured = text::measure(span.text, i);
      if (measured.bytes == 0)
        break;
      const int columns = static_cast<int>(measured.columns);
      if (columns > 0 && used + columns > width) {
        if (used < width)
          add_span(out, "…", Style::Dim);
        return out;
      }
      add_span(out, span.text.substr(i, measured.bytes), span.style);
      used += std::max(0, columns);
      i += measured.bytes;
    }
  }
  return out;
}

std::vector<Span> dim_line(std::string_view text, int width) {
  std::vector<Span> spans;
  add_span(spans, std::string(text), Style::Dim);
  return truncate_spans(spans, width);
}

const std::string *line_at(const std::vector<std::string> &lines,
                           std::size_t one_based) {
  if (one_based == 0 || one_based > lines.size())
    return nullptr;
  return &lines[one_based - 1];
}

Change make_change(const Diff &diff, int first, int last,
                   const std::vector<int> &ans_indices,
                   const std::vector<int> &out_indices, std::size_t k) {
  Change change;
  change.diff_first = first;
  change.diff_last = last;
  if (k < ans_indices.size()) {
    const DiffLine &line = diff.lines[ans_indices[k]];
    change.has_ans = true;
    change.ans_line = line.ans_line;
    change.ans_text = line.text;
  }
  if (k < out_indices.size()) {
    const DiffLine &line = diff.lines[out_indices[k]];
    change.has_out = true;
    change.out_line = line.out_line;
    change.out_text = line.text;
  }
  return change;
}

void build_changes(Document &document) {
  const Diff &diff = document.diff;
  std::size_t i = 0;
  while (i < diff.lines.size()) {
    if (diff.lines[i].kind == DiffLine::Kind::Same) {
      ++i;
      continue;
    }
    const int first = static_cast<int>(i);
    std::vector<int> ans_indices;
    std::vector<int> out_indices;
    while (i < diff.lines.size() &&
           diff.lines[i].kind != DiffLine::Kind::Same) {
      if (diff.lines[i].kind == DiffLine::Kind::Ans)
        ans_indices.push_back(static_cast<int>(i));
      else if (diff.lines[i].kind == DiffLine::Kind::Out)
        out_indices.push_back(static_cast<int>(i));
      ++i;
    }
    const int last = static_cast<int>(i) - 1;
    const std::size_t count = std::max(ans_indices.size(), out_indices.size());
    for (std::size_t k = 0; k < count; ++k)
      document.changes.push_back(
          make_change(diff, first, last, ans_indices, out_indices, k));
  }
}

std::vector<const DiffLine *> context_before(const Diff &diff, int first,
                                             int count) {
  std::vector<const DiffLine *> out;
  for (int i = first - 1; i >= 0 && static_cast<int>(out.size()) < count; --i) {
    if (diff.lines[static_cast<std::size_t>(i)].kind != DiffLine::Kind::Same)
      break;
    out.push_back(&diff.lines[static_cast<std::size_t>(i)]);
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::vector<const DiffLine *> context_after(const Diff &diff, int last,
                                            int count) {
  std::vector<const DiffLine *> out;
  for (int i = last + 1; i < static_cast<int>(diff.lines.size()) &&
                         static_cast<int>(out.size()) < count;
       ++i) {
    if (diff.lines[static_cast<std::size_t>(i)].kind != DiffLine::Kind::Same)
      break;
    out.push_back(&diff.lines[static_cast<std::size_t>(i)]);
  }
  return out;
}

Row context_row(const DiffLine &line, int width) {
  Row row;
  row.kind = RowKind::Context;
  row.out_line = static_cast<int>(line.out_line);
  row.ans_line = static_cast<int>(line.ans_line);
  row.out = dim_line(line.text, width);
  return row;
}

Row long_context_row(const std::vector<std::string> &actual,
                     const std::vector<std::string> &expected,
                     std::size_t out_line, std::size_t ans_line, int left_width,
                     int right_width) {
  Row row;
  row.kind = RowKind::Context;
  row.out_line = static_cast<int>(out_line);
  row.ans_line = static_cast<int>(ans_line);
  if (const std::string *text = line_at(actual, out_line))
    row.out = dim_line(*text, left_width);
  if (const std::string *text = line_at(expected, ans_line))
    row.ans = dim_line(*text, right_width);
  return row;
}

} // namespace

Document prepare(std::string_view expected, std::string_view actual) {
  Document document;
  document.expected_lines = split_lines(expected);
  document.actual_lines = split_lines(actual);
  document.diff = compute_diff(std::string(expected), std::string(actual));
  document.identical = document.diff.identical;
  if (!document.identical)
    build_changes(document);
  return document;
}

View render(const Document &document, const Window &window) {
  View view;
  view.identical = document.identical;
  view.changed_count = static_cast<int>(document.changes.size());
  if (document.identical || document.changes.empty())
    return view;

  const int width = std::max(16, window.width);
  const int height = std::max(4, window.height);
  const int context = std::max(0, window.context);
  const int focus =
      clamp_int(window.focus, 0, static_cast<int>(document.changes.size()) - 1);
  view.focus = focus;

  const Change &change = document.changes[static_cast<std::size_t>(focus)];
  const std::vector<const DiffLine *> all_before =
      context_before(document.diff, change.diff_first, height);
  const std::vector<const DiffLine *> all_after =
      context_after(document.diff, change.diff_last, height);

  std::size_t max_line_number = std::max(change.out_line, change.ans_line);
  for (const DiffLine *line : all_before) {
    max_line_number =
        std::max(max_line_number, std::max(line->out_line, line->ans_line));
  }
  for (const DiffLine *line : all_after) {
    max_line_number =
        std::max(max_line_number, std::max(line->out_line, line->ans_line));
  }
  max_line_number = std::min<std::size_t>(
      std::max<std::size_t>(1, max_line_number),
      std::max<std::size_t>(1, std::max(document.expected_lines.size(),
                                        document.actual_lines.size())));
  view.line_width = digits_of(max_line_number);
  const int short_text_width = std::max(8, width - view.line_width - 1);

  std::vector<Span> short_out;
  std::vector<Span> short_ans;
  token_diff(change.out_text, change.ans_text, Style::Out, Style::OutToken,
             Style::Ans, Style::AnsToken, short_out, short_ans);
  const std::vector<std::vector<Span>> short_out_rows =
      wrap_spans(short_out, short_text_width);
  const std::vector<std::vector<Span>> short_ans_rows =
      wrap_spans(short_ans, short_text_width);

  const int current_rows =
      static_cast<int>(short_out_rows.size() + short_ans_rows.size());
  const bool short_fits = height > 4 && current_rows <= height - 4;

  if (short_fits) {
    view.layout = Layout::Short;
    view.left_width = short_text_width;
    view.right_width = 0;
    view.scrollable = false;

    std::vector<Row> before;
    std::vector<Row> after;
    for (const DiffLine *line : all_before)
      before.push_back(context_row(*line, short_text_width));
    for (const DiffLine *line : all_after)
      after.push_back(context_row(*line, short_text_width));

    std::vector<Row> current_rows_view;
    for (const auto &spans : short_out_rows) {
      Row row;
      row.kind = RowKind::Out;
      row.out_line = static_cast<int>(change.out_line);
      row.current = true;
      row.out = spans;
      current_rows_view.push_back(std::move(row));
    }
    for (const auto &spans : short_ans_rows) {
      Row row;
      row.kind = RowKind::Ans;
      row.ans_line = static_cast<int>(change.ans_line);
      row.current = true;
      row.out = spans;
      current_rows_view.push_back(std::move(row));
    }

    int overflow = static_cast<int>(before.size() + current_rows_view.size() +
                                    after.size()) -
                   height;
    while (overflow > 0) {
      if (!after.empty()) {
        after.pop_back();
        --overflow;
      } else if (!before.empty()) {
        before.erase(before.begin());
        --overflow;
      } else {
        break;
      }
      view.truncated = true;
    }

    std::vector<Row> rows;
    rows.insert(rows.end(), before.begin(), before.end());
    rows.insert(rows.end(), current_rows_view.begin(), current_rows_view.end());
    rows.insert(rows.end(), after.begin(), after.end());

    view.rows = std::move(rows);
    view.total_rows = static_cast<int>(view.rows.size());
    view.top = 0;
    view.focus_row = 0;
    for (std::size_t i = 0; i < view.rows.size(); ++i) {
      if (view.rows[i].current) {
        view.focus_row = static_cast<int>(i);
        break;
      }
    }
    return view;
  }

  // Long layout: left/right split, token diff, context and scrolling.
  view.layout = Layout::Long;
  const int line_block = view.line_width + 1;
  const int gap = 1;
  const int left_width = std::max(8, (width - gap - 2 * line_block) / 2);
  const int right_width =
      std::max(8, width - gap - line_block - left_width - line_block);
  view.left_width = left_width;
  view.right_width = right_width;

  std::vector<Span> long_out;
  std::vector<Span> long_ans;
  token_diff(change.out_text, change.ans_text, Style::Normal, Style::OutToken,
             Style::Normal, Style::AnsToken, long_out, long_ans);
  const std::vector<std::vector<Span>> focus_out_rows =
      wrap_spans(long_out, left_width);
  const std::vector<std::vector<Span>> focus_ans_rows =
      wrap_spans(long_ans, right_width);
  const std::size_t focus_height =
      std::max(focus_out_rows.size(), focus_ans_rows.size());

  std::vector<Row> above;
  for (int k = context; k >= 1; --k) {
    const std::size_t out_line =
        change.out_line > static_cast<std::size_t>(k) ? change.out_line - k : 0;
    const std::size_t ans_line =
        change.ans_line > static_cast<std::size_t>(k) ? change.ans_line - k : 0;
    if (out_line == 0 && ans_line == 0)
      continue;
    above.push_back(long_context_row(document.actual_lines,
                                     document.expected_lines, out_line,
                                     ans_line, left_width, right_width));
  }

  std::vector<Row> focus_rows;
  for (std::size_t i = 0; i < focus_height; ++i) {
    Row row;
    row.kind = RowKind::Both;
    row.out_line = static_cast<int>(change.out_line);
    row.ans_line = static_cast<int>(change.ans_line);
    row.current = true;
    if (i < focus_out_rows.size())
      row.out = focus_out_rows[i];
    if (i < focus_ans_rows.size())
      row.ans = focus_ans_rows[i];
    focus_rows.push_back(std::move(row));
  }

  std::vector<Row> below;
  for (int k = 1; k <= context; ++k) {
    const std::size_t out_line = change.out_line == 0 ? 0 : change.out_line + k;
    const std::size_t ans_line = change.ans_line == 0 ? 0 : change.ans_line + k;
    if (out_line == 0 && ans_line == 0)
      continue;
    if (out_line > document.actual_lines.size() &&
        ans_line > document.expected_lines.size())
      break;
    below.push_back(long_context_row(document.actual_lines,
                                     document.expected_lines, out_line,
                                     ans_line, left_width, right_width));
  }

  std::vector<Row> all_rows;
  all_rows.insert(all_rows.end(), above.begin(), above.end());
  const int focus_row = static_cast<int>(all_rows.size());
  all_rows.insert(all_rows.end(), focus_rows.begin(), focus_rows.end());
  all_rows.insert(all_rows.end(), below.begin(), below.end());

  view.total_rows = static_cast<int>(all_rows.size());
  view.scrollable = view.total_rows > height;
  const int max_top = std::max(0, view.total_rows - height);
  int top = 0;
  if (window.top < 0)
    top = clamp_int(focus_row - height / 2, 0, max_top);
  else
    top = clamp_int(window.top, 0, max_top);
  view.top = top;
  view.focus_row = focus_row;

  const int end = std::min(view.total_rows, top + height);
  if (top < end)
    view.rows.assign(all_rows.begin() + top, all_rows.begin() + end);
  return view;
}

} // namespace wa
} // namespace batch
} // namespace coding

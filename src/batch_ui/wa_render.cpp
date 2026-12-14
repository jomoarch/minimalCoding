#include "batch_ui/wa_render.hpp"

#include "base/text.hpp"
#include "batch_ui/theme.hpp"

#include <string>
#include <vector>

// <windows.h> (pulled in by batch/kernel.hpp) defines an RGB macro that would
// otherwise break ftxui::Color::RGB.
#ifdef RGB
#undef RGB
#endif

namespace coding {
namespace batch_ui {

namespace {

ftxui::Decorator current_background() {
  // A low-contrast band, so the focused changed line stays readable in both
  // dark and light terminals (the token colors are drawn on top of it).
  return ftxui::bgcolor(ftxui::Color::RGB(31, 41, 55));
}

ftxui::Element number_cell(int number, int width) {
  const std::string cell =
      number > 0 ? coding::text::pad_left(std::to_string(number),
                                          static_cast<std::size_t>(width))
                 : std::string(static_cast<std::size_t>(width), ' ');
  return ftxui::text(cell) | ftxui::color(ftxui::Color::GrayDark);
}

ftxui::Element span_row(const std::vector<batch::wa::Span> &spans, int width) {
  ftxui::Elements parts;
  parts.reserve(spans.size());
  for (const batch::wa::Span &span : spans)
    parts.push_back(wa_span(span));
  return ftxui::hbox(std::move(parts)) |
         ftxui::size(ftxui::WIDTH, ftxui::EQUAL, width);
}

int short_line_number(const batch::wa::Row &row) {
  switch (row.kind) {
  case batch::wa::RowKind::Ans:
    return row.ans_line != 0 ? row.ans_line : row.out_line;
  case batch::wa::RowKind::Context:
  case batch::wa::RowKind::Out:
  case batch::wa::RowKind::Both:
    break;
  }
  return row.out_line != 0 ? row.out_line : row.ans_line;
}

} // namespace

ftxui::Element render_wa_span(const batch::wa::Span &span) {
  return wa_span(span);
}

ftxui::Element render_wa_row(const batch::wa::Row &row,
                             const batch::wa::View &view) {
  if (view.layout == batch::wa::Layout::Long) {
    const int line_block = view.line_width + 1;
    ftxui::Element left =
        ftxui::hbox({number_cell(row.out_line, view.line_width),
                     ftxui::text(" "), span_row(row.out, view.left_width)}) |
        ftxui::size(ftxui::WIDTH, ftxui::EQUAL, line_block + view.left_width);
    ftxui::Element right =
        ftxui::hbox({number_cell(row.ans_line, view.line_width),
                     ftxui::text(" "), span_row(row.ans, view.right_width)}) |
        ftxui::size(ftxui::WIDTH, ftxui::EQUAL, line_block + view.right_width);

    ftxui::Element element =
        ftxui::hbox({std::move(left), ftxui::separator(), std::move(right)});
    if (row.current)
      element = std::move(element) | current_background();
    return element;
  }

  ftxui::Element element =
      ftxui::hbox({number_cell(short_line_number(row), view.line_width),
                   ftxui::text(" "), span_row(row.out, view.left_width)});
  if (row.current)
    element = std::move(element) | current_background();
  return element;
}

ftxui::Element render_wa_view(const batch::wa::View &view) {
  if (view.identical || view.rows.empty())
    return ftxui::text("");

  ftxui::Elements rows;
  rows.reserve(view.rows.size());
  for (const batch::wa::Row &row : view.rows)
    rows.push_back(render_wa_row(row, view));
  return ftxui::vbox(std::move(rows));
}

} // namespace batch_ui
} // namespace coding

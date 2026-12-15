#include "batch_ui/views.hpp"

#include "base/text.hpp"
#include "batch_ui/controller.hpp"
#include "batch_ui/theme.hpp"
#include "batch_ui/wa_render.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/component_options.hpp"
#include "ftxui/screen/terminal.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

// <windows.h> (pulled in by batch/kernel.hpp) defines an RGB macro that would
// otherwise break ftxui::Color::RGB.
#ifdef RGB
#undef RGB
#endif

namespace coding {
namespace batch_ui {

namespace {

using ftxui::Element;
using ftxui::Elements;
using ftxui::text;

constexpr int kLeftPanePercent = 38;
constexpr int kLeftPaneMin = 40;
constexpr int kLeftPaneMax = 56;
constexpr int kLabelWidth = 13;
constexpr int kNumberWidth = 4;
constexpr int kVerdictWidth = 4;

ftxui::Color selection_background() {
  // Matches the mockup's low-contrast row highlight; readable in both dark and
  // light terminals because the text colors are drawn on top of it.
  return ftxui::Color::RGB(31, 41, 55);
}

ftxui::Component flat_button(std::string label,
                             std::function<void()> on_click) {
  ftxui::ButtonOption option;
  option.label = std::move(label);
  option.on_click = std::move(on_click);
  option.transform = [](const ftxui::EntryState &state) {
    Element element = text("[" + state.label + "]");
    if (state.focused)
      element = element | ftxui::inverted;
    return element;
  };
  return ftxui::Button(option);
}

// Single-line field that only keeps decimal digits: the runtime limits are
// plain non-negative integers, so typing letters or a sign is simply ignored.
ftxui::InputOption digits_option(std::string *target) {
  ftxui::InputOption option;
  option.multiline = false;
  option.on_change = [target] {
    std::string digits;
    digits.reserve(target->size());
    for (const char c : *target) {
      if (c >= '0' && c <= '9')
        digits.push_back(c);
    }
    // Keep it inside what the parser accepts (and far away from overflow).
    if (digits.size() > 9)
      digits.resize(9);
    if (digits != *target)
      *target = std::move(digits);
  };
  return option;
}

std::vector<std::string> split_lines(const std::string &value) {
  std::vector<std::string> lines;
  std::size_t begin = 0;
  while (begin <= value.size()) {
    const std::size_t nl = value.find('\n', begin);
    const std::size_t end = nl == std::string::npos ? value.size() : nl;
    std::string line = value.substr(begin, end - begin);
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    lines.push_back(std::move(line));
    if (nl == std::string::npos)
      break;
    begin = nl + 1;
  }
  return lines;
}

std::size_t utf8_length(unsigned char lead) {
  if ((lead & 0x80u) == 0)
    return 1;
  if ((lead & 0xE0u) == 0xC0u)
    return 2;
  if ((lead & 0xF0u) == 0xE0u)
    return 3;
  if ((lead & 0xF8u) == 0xF0u)
    return 4;
  return 1;
}

// Truncates UTF-8 text to `width` display columns, padding with spaces.
std::string fit_cells(const std::string &utf8, std::size_t width) {
  std::string out;
  std::size_t used = 0;
  std::size_t i = 0;
  while (i < utf8.size()) {
    const std::size_t length = utf8_length(static_cast<unsigned char>(utf8[i]));
    if (i + length > utf8.size())
      break;
    const std::string ch = utf8.substr(i, length);
    const std::size_t cells = coding::text::display_width(ch);
    if (used + cells > width) {
      out += "~";
      ++used;
      break;
    }
    out += ch;
    used += cells;
    i += length;
  }
  while (used < width) {
    out.push_back(' ');
    ++used;
  }
  return out;
}

Element centered_text(const std::string &message, ftxui::Color color) {
  // paragraph() wraps to the available width; the doc's "no paragraph" rule is
  // about the compile-error view, whose scroll math needs exact lines.
  return ftxui::vbox({ftxui::filler(),
                      ftxui::paragraphAlignCenter(message) |
                          ftxui::color(color) | ftxui::hcenter,
                      ftxui::filler()});
}

Element runtime_row(const char *label, const ftxui::Component &input,
                    const char *unit) {
  Elements parts;
  parts.push_back(text(coding::text::pad_right(
                      label, static_cast<std::size_t>(kLabelWidth))) |
                  ftxui::color(ftxui::Color::GrayDark));
  parts.push_back(input->Render() | ftxui::flex);
  if (unit != nullptr && *unit != '\0')
    parts.push_back(text(std::string(" ") + unit) |
                    ftxui::color(ftxui::Color::GrayDark));
  return ftxui::hbox(std::move(parts));
}

Element stat_item(const char *key, const std::string &value) {
  return ftxui::hbox({text(key) | ftxui::color(ftxui::Color::GrayDark),
                      text(" "), text(value)});
}

// A 4-column cell: "pending"/"running" from the kernel are too wide for the
// case list, so they get short forms here.
std::string verdict_cell_text(batch::Verdict verdict) {
  switch (verdict) {
  case batch::Verdict::Pending:
    return "--";
  case batch::Verdict::Running:
    return "run";
  default:
    break;
  }
  return batch::verdict_name(verdict);
}

Element key_value(const char *key, Element value) {
  return ftxui::hbox({text(coding::text::pad_right(
                          key, static_cast<std::size_t>(kLabelWidth))) |
                          ftxui::color(ftxui::Color::GrayDark),
                      std::move(value)});
}

void push_note(Elements &rows, const char *key, const std::string &note) {
  const std::vector<std::string> lines = split_lines(note);
  const std::string pad(static_cast<std::size_t>(kLabelWidth), ' ');
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const std::string label =
        i == 0 ? coding::text::pad_right(key,
                                         static_cast<std::size_t>(kLabelWidth))
               : pad;
    rows.push_back(ftxui::hbox(
        {text(label) | ftxui::color(ftxui::Color::GrayDark), text(lines[i])}));
  }
}

Element browse_info(Controller &controller) {
  UiState &state = controller.state();
  const std::size_t index = state.browse.case_index;
  Elements rows;

  if (index < state.snapshot.results.size()) {
    const batch::CaseResult &result = state.snapshot.results[index];
    rows.push_back(
        key_value("verdict", verdict_text(batch::verdict_name(result.verdict),
                                          result.verdict)));

    if (result.verdict == batch::Verdict::RuntimeError && !result.note.empty())
      push_note(rows, "note", result.note);

    rows.push_back(key_value("cpu", text(format_ms(result.cpu))));
    rows.push_back(key_value("memory", text(human_size(result.memory))));
    rows.push_back(key_value("output", text(human_size(result.output_bytes))));

    if (result.verdict != batch::Verdict::RuntimeError && !result.note.empty())
      push_note(rows, "note", result.note);
  }

  rows.push_back(text(""));
  rows.push_back(text("Esc back | Left/Right previous/next | s save") |
                 ftxui::color(ftxui::Color::GrayDark));
  return ftxui::vbox(std::move(rows));
}

} // namespace

int left_pane_width(int terminal_width) {
  const int scaled = terminal_width * kLeftPanePercent / 100;
  return std::max(kLeftPaneMin, std::min(scaled, kLeftPaneMax));
}

Views build_views(Controller &controller) {
  Views views;
  UiState &state = controller.state();

  ftxui::InputOption path_option;
  path_option.multiline = false;

  views.source_input = ftxui::Input(&state.source_text, path_option);
  views.source_browse =
      flat_button("browse", [&controller] { controller.browse_source(); });
  views.cases_input = ftxui::Input(&state.cases_text, path_option);
  views.cases_browse =
      flat_button("browse", [&controller] { controller.browse_cases(); });
  views.time_input = ftxui::Input(&state.time_limit_text,
                                  digits_option(&state.time_limit_text));
  views.memory_input = ftxui::Input(&state.memory_limit_text,
                                    digits_option(&state.memory_limit_text));
  views.threads_input =
      ftxui::Input(&state.threads_text, digits_option(&state.threads_text));

  // The right pane is custom drawn: it has no children of its own, but it can
  // still be focused so the left inputs stop eating character keys. The
  // bool-taking Renderer overload is the focusable one; the plain overload is
  // not (Focusable() stays false), which would keep the left pane focused.
  views.right = ftxui::Renderer([&controller](bool /*focused*/) {
    const ftxui::Dimensions size = ftxui::Terminal::Size();
    const int left_w = left_pane_width(size.dimx);
    return view_right(controller, std::max(8, size.dimx - left_w), size.dimy);
  });

  views.apply = flat_button("apply", [&controller, right = views.right] {
    controller.apply_options();
    if (right)
      right->TakeFocus();
  });

  auto source_row =
      ftxui::Container::Horizontal({views.source_input, views.source_browse});
  auto cases_row =
      ftxui::Container::Horizontal({views.cases_input, views.cases_browse});
  auto runtime_rows = ftxui::Container::Vertical(
      {views.time_input, views.memory_input, views.threads_input});
  auto apply_row = ftxui::Container::Horizontal({views.apply});
  auto left_rows = ftxui::Container::Vertical(
      {source_row, cases_row, runtime_rows, apply_row});

  // `views` is returned by value; the renderer captures a copy of the leaf
  // components (shared_ptr copies) so nothing dangles after the return.
  Views leaves = views;
  views.left = ftxui::Renderer(left_rows, [&controller, leaves]() mutable {
    return view_left(controller, leaves);
  });

  views.root = ftxui::Container::Horizontal({views.left, views.right});
  return views;
}

Element view_left(Controller &controller, Views &views) {
  UiState &state = controller.state();

  const ftxui::Color source_color =
      state.source_error ? ftxui::Color::Red
                         : (state.source_status.rfind("up-to-date", 0) == 0
                                ? ftxui::Color::GrayDark
                                : ftxui::Color::Green);
  const ftxui::Color cases_color =
      state.cases_error ? ftxui::Color::Red : ftxui::Color::GrayDark;

  Elements rows;
  rows.push_back(text("SOURCE") | ftxui::color(ftxui::Color::GrayDark));
  rows.push_back(ftxui::hbox({views.source_input->Render() | ftxui::flex,
                              text(" "), views.source_browse->Render()}));
  rows.push_back(text(""));
  rows.push_back(text(state.source_status) | ftxui::color(source_color));

  rows.push_back(ftxui::separator());

  rows.push_back(text("CASES") | ftxui::color(ftxui::Color::GrayDark));
  rows.push_back(ftxui::hbox({views.cases_input->Render() | ftxui::flex,
                              text(" "), views.cases_browse->Render()}));
  rows.push_back(text(state.cases_status) | ftxui::color(cases_color));

  rows.push_back(ftxui::separator());

  rows.push_back(text("RUNTIME") | ftxui::color(ftxui::Color::GrayDark));
  rows.push_back(runtime_row("time limit", views.time_input, "ms"));
  rows.push_back(runtime_row("memory limit", views.memory_input, "MB"));
  rows.push_back(runtime_row("max threads", views.threads_input, ""));

  rows.push_back(ftxui::filler());
  rows.push_back(ftxui::hbox({ftxui::filler(), views.apply->Render()}));

  return ftxui::vbox(std::move(rows)) | ftxui::borderLight |
         ftxui::size(ftxui::WIDTH, ftxui::EQUAL,
                     left_pane_width(ftxui::Terminal::Size().dimx));
}

Element view_right(Controller &controller, int width, int height) {
  UiState &state = controller.state();
  const int inner_width = std::max(8, width - 1);

  Element body;
  switch (state.mode) {
  case RightMode::Empty:
    body = view_empty();
    break;
  case RightMode::Loading:
    body = view_loading(controller, inner_width, height);
    break;
  case RightMode::CompileError:
    body = view_compile_error(controller, inner_width, height);
    break;
  case RightMode::NoCases:
    body = view_no_cases(controller, inner_width, height);
    break;
  case RightMode::Run:
    body = view_run(controller, inner_width, height);
    break;
  case RightMode::Browse:
    body = view_browse(controller, inner_width, height);
    break;
  }

  // The right pane must not grow with its content: a long compile-error line
  // or a long case name would otherwise squeeze the fixed-width left pane.
  return ftxui::hbox({text(" "), std::move(body) | ftxui::flex |
                                     ftxui::reflect(state.hit.right_pane)}) |
         ftxui::size(ftxui::WIDTH, ftxui::EQUAL, width);
}

Element view_run(Controller &controller, int width, int height) {
  const int list_height = std::max(1, height - kRunChromeRows);
  return ftxui::vbox({
      view_topbar(controller) | ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, 1),
      view_case_list(controller, width, list_height) | ftxui::flex,
      view_progress(controller) | ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, 1),
  });
}

Element view_topbar(Controller &controller) {
  UiState &state = controller.state();

  const bool running =
      state.snapshot.running || state.run_status == RunStatus::Running;
  const bool ready = !running && state.run_status == RunStatus::Ready;
  const bool dashes = running || ready;

  const std::string label = running ? "Running" : "Finish";
  const ftxui::Color label_color =
      running ? ftxui::Color::Yellow
              : (ready ? ftxui::Color::GrayDark : ftxui::Color::Green);

  const std::string wall =
      dashes ? "-- ms" : format_ms(state.snapshot.run_wall);
  const std::string cpu = dashes ? "-- ms" : format_ms(state.snapshot.max_cpu);
  const std::string memory =
      dashes ? "-- MB" : human_size(state.snapshot.max_memory);

  // Narrow panes drop the stat labels instead of clipping the [run] button.
  const int term_w = ftxui::Terminal::Size().dimx;
  const int pane_w = std::max(8, term_w - left_pane_width(term_w) - 1);
  const bool compact = pane_w < 58;

  Element button = text(running ? "[kill]" : "[run]");
  if (!running && !controller.can_run())
    button = std::move(button) | ftxui::color(ftxui::Color::GrayDark);
  button = std::move(button) | ftxui::reflect(state.hit.run_button);

  Elements row;
  row.push_back(text(label) | ftxui::color(label_color));

  if (compact) {
    row.push_back(text("  "));
    row.push_back(text(dashes ? "--" : wall));
    row.push_back(text("  "));
    row.push_back(text(dashes ? "--" : cpu));
    row.push_back(text("  "));
    row.push_back(text(dashes ? "--" : memory));
  } else {
    row.push_back(text("   "));
    row.push_back(stat_item("wall", wall));
    row.push_back(text("  "));
    row.push_back(stat_item("cpu max", cpu));
    row.push_back(text("  "));
    row.push_back(stat_item("mem max", memory));
  }

  row.push_back(ftxui::filler());
  row.push_back(std::move(button));
  return ftxui::hbox(std::move(row));
}

Element view_case_list(Controller &controller, int width, int height) {
  UiState &state = controller.state();
  const std::vector<batch::Case> &cases = controller.cases();
  const std::vector<batch::CaseResult> &results = state.snapshot.results;
  const int total = static_cast<int>(std::min(cases.size(), results.size()));

  const int name_width = std::max(8, width - kNumberWidth - 1 - kVerdictWidth);

  Elements rows;
  const int first = std::max(0, state.case_scroll);
  const int last = std::min(total, first + std::max(1, height));
  for (int i = first; i < last; ++i) {
    const batch::CaseResult &result = results[static_cast<std::size_t>(i)];
    const batch::Verdict verdict = result.verdict;

    Element name = text(fit_cells(cases[static_cast<std::size_t>(i)].name,
                                  static_cast<std::size_t>(name_width)));
    if (verdict != batch::Verdict::Pending)
      name = std::move(name) | ftxui::color(verdict_color(verdict));

    Element row = ftxui::hbox({
        text(coding::text::pad_left(std::to_string(i + 1),
                                    static_cast<std::size_t>(kNumberWidth))) |
            ftxui::color(ftxui::Color::GrayDark),
        text(" "),
        std::move(name),
        verdict_text(
            coding::text::pad_left(verdict_cell_text(verdict),
                                   static_cast<std::size_t>(kVerdictWidth)),
            verdict),
    });

    if (static_cast<int>(state.selected_case) == i)
      row = std::move(row) | ftxui::bgcolor(selection_background());
    rows.push_back(std::move(row));
  }

  return ftxui::vbox(std::move(rows)) | ftxui::flex |
         ftxui::reflect(state.hit.case_list);
}

Element view_progress(Controller &controller) {
  UiState &state = controller.state();
  const std::size_t total = state.snapshot.results.size();
  const std::size_t done =
      state.progress_frozen ? state.frozen_done : state.snapshot.done;
  const float ratio =
      total == 0 ? 0.0f : static_cast<float>(done) / static_cast<float>(total);

  return ftxui::hbox({
             ftxui::gauge(ratio) | ftxui::flex,
             text(std::to_string(done) + " / " + std::to_string(total)) |
                 ftxui::align_right |
                 ftxui::size(ftxui::WIDTH, ftxui::EQUAL, 10),
         }) |
         ftxui::reflect(state.hit.progress);
}

Element view_browse(Controller &controller, int width, int height) {
  UiState &state = controller.state();
  const int body_height = std::max(1, height - kBrowseChromeRows);

  Element body;
  if (state.browse.is_wa) {
    const batch::wa::View view =
        controller.make_browse_view(std::max(16, width), body_height);
    if (view.identical)
      body = centered_text("output matches the expected answer",
                           ftxui::Color::GrayDark);
    else if (view.rows.empty())
      body = centered_text("no diff to show", ftxui::Color::GrayDark);
    else
      body = render_wa_view(view) | ftxui::flex |
             ftxui::reflect(state.hit.diff_area);
  } else {
    body = browse_info(controller) | ftxui::flex |
           ftxui::reflect(state.hit.diff_area);
  }

  return ftxui::vbox({
      view_browse_head(controller) |
          ftxui::size(ftxui::HEIGHT, ftxui::EQUAL, 1),
      std::move(body) | ftxui::flex,
  });
}

Element view_browse_head(Controller &controller) {
  UiState &state = controller.state();
  const std::vector<batch::Case> &cases = controller.cases();
  const std::vector<batch::CaseResult> &results = state.snapshot.results;
  const std::size_t index = state.browse.case_index;
  const bool valid = index < cases.size();
  const bool has_prev = valid && index > 0;
  const bool has_next = valid && index + 1 < cases.size();

  Elements row;

  Element prev = text("<");
  if (!has_prev)
    prev = std::move(prev) | ftxui::color(ftxui::Color::GrayDark);
  row.push_back(std::move(prev) | ftxui::reflect(state.hit.prev_case));

  if (has_prev)
    row.push_back(text(" " + cases[index - 1].name) |
                  ftxui::color(ftxui::Color::GrayDark));

  row.push_back(ftxui::filler());

  row.push_back(text("#" + std::to_string(index + 1) + " ") |
                ftxui::color(ftxui::Color::GrayDark));
  if (valid)
    row.push_back(text(cases[index].name));
  if (index < results.size()) {
    const batch::Verdict verdict = results[index].verdict;
    row.push_back(text(" "));
    row.push_back(verdict_text(batch::verdict_name(verdict), verdict));
  }

  row.push_back(ftxui::filler());

  if (has_next)
    row.push_back(text(cases[index + 1].name + " ") |
                  ftxui::color(ftxui::Color::GrayDark));

  Element next = text(">");
  if (!has_next)
    next = std::move(next) | ftxui::color(ftxui::Color::GrayDark);
  row.push_back(std::move(next) | ftxui::reflect(state.hit.next_case));

  return ftxui::hbox(std::move(row));
}

Element view_compile_error(Controller &controller, int width, int height) {
  (void)width;
  UiState &state = controller.state();
  const std::vector<std::string> lines = split_lines(state.compile_text);
  const int visible = std::max(1, height - kCompileChromeRows);
  const int max_scroll = std::max(0, static_cast<int>(lines.size()) - visible);
  const int top = std::max(0, std::min(state.compile_scroll, max_scroll));

  Elements body;
  const int last = std::min(static_cast<int>(lines.size()), top + visible);
  for (int i = top; i < last; ++i)
    body.push_back(text(lines[static_cast<std::size_t>(i)]));

  return ftxui::vbox({
      text("compile error") | ftxui::color(ftxui::Color::Red) | ftxui::bold,
      ftxui::separator(),
      ftxui::vbox(std::move(body)) | ftxui::flex |
          ftxui::reflect(state.hit.compile_area),
  });
}

Element view_no_cases(Controller &controller, int width, int height) {
  (void)width;
  (void)height;
  const UiState &state = controller.state();
  const std::string message = state.no_cases_message.empty()
                                  ? "no cases found"
                                  : state.no_cases_message;
  return centered_text(message, ftxui::Color::GrayDark);
}

Element view_loading(Controller &controller, int width, int height) {
  (void)width;
  (void)height;
  const UiState &state = controller.state();
  return centered_text(state.loading_message, ftxui::Color::GrayDark);
}

Element view_empty() { return text(""); }

Element view_toast(Controller &controller) {
  const UiState &state = controller.state();
  if (state.toast.empty())
    return text("");

  // Bottom-right chip. The filler keeps the chip on the last row, so an
  // overlay composed with align_right does not clear a full-height strip.
  Element chip = text(" " + state.toast + " ") |
                 ftxui::color(ftxui::Color::Yellow) |
                 ftxui::bgcolor(ftxui::Color::Black) | ftxui::clear_under;
  return ftxui::vbox({ftxui::filler(), std::move(chip)});
}

} // namespace batch_ui
} // namespace coding

#include "datagen/screen.hpp"

#include "datagen/data_gen.hpp"
#include "base/text.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/mouse.hpp"
#include "ftxui/component/screen_interactive.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/screen.hpp"
#include "io/config.hpp"

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace coding {
namespace datagen {

namespace {

using namespace ftxui;

using ftxui::text;

constexpr int kGroupListTop = 4;
constexpr int kToggleLeft = 20;
constexpr int kToggleRight = 22;

enum class Dialog {
  None,
  EditGroup,
  ConfirmEdit,
  TargetPolicy,
  ConfirmCleanup
};

std::string human_size(std::uintmax_t bytes) {
  static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 4) {
    value /= 1024.0;
    ++unit;
  }
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), unit == 0 ? "%.0f %s" : "%.1f %s",
                value, units[unit]);
  return buffer;
}

std::string to_utf8(const wchar_t *wide, int units) {
  if (wide == nullptr || units <= 0)
    return {};
  const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, wide, units, nullptr, 0,
                                          nullptr, nullptr);
  if (bytes <= 0)
    return {};
  std::string out(static_cast<std::size_t>(bytes), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, wide, units, out.data(), bytes, nullptr,
                        nullptr);
  return out;
}

std::string pick_file(const wchar_t *title) {
  wchar_t buffer[32768]{};
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = L"C++ source (*.cpp)\0*.cpp\0All files (*.*)\0*.*\0";
  ofn.lpstrFile = buffer;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buffer));
  ofn.lpstrTitle = title;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (!::GetOpenFileNameW(&ofn))
    return {};
  return to_utf8(buffer, static_cast<int>(std::wcslen(buffer)));
}

std::string pick_folder(const wchar_t *title) {
  wchar_t buffer[32768]{};
  BROWSEINFOW info{};
  info.lpszTitle = title;
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST id = ::SHBrowseForFolderW(&info);
  if (id == nullptr)
    return {};
  const bool ok = ::SHGetPathFromIDListW(id, buffer) != FALSE;
  ::CoTaskMemFree(id);
  return ok ? to_utf8(buffer, static_cast<int>(std::wcslen(buffer)))
            : std::string();
}

std::string path_text(const std::filesystem::path &path) {
  return path.empty() ? std::string("(none)") : path.string();
}

std::string digits_of(std::size_t value) {
  std::ostringstream oss;
  oss << value;
  return oss.str();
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
      out += "…";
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

bool parse_count(const std::string &text, std::size_t &out) {
  if (text.empty())
    return false;
  std::size_t value = 0;
  for (char c : text) {
    if (c < '0' || c > '9')
      return false;
    value = value * 10 + static_cast<std::size_t>(c - '0');
    if (value > 100000)
      return false;
  }
  if (value == 0)
    return false;
  out = value;
  return true;
}

std::filesystem::path suggest_suffix(const std::filesystem::path &target) {
  const std::filesystem::path parent = target.parent_path();
  const std::string stem = target.filename().string();
  for (int i = 1; i < 10000; ++i) {
    const std::filesystem::path candidate =
        parent / (stem + "_" + std::to_string(i));
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec))
      return candidate;
  }
  return target;
}

Component flat_button(ConstStringRef label, std::function<void()> on_click) {
  ButtonOption option;
  option.label = label;
  option.on_click = std::move(on_click);
  option.transform = [](const EntryState &state) {
    Element element = text(std::string("[") + state.label + "]");
    if (state.focused)
      element = element | inverted;
    return element;
  };
  return Button(option);
}

Element at_position(Element content, int x, int y) {
  if (x < 0)
    x = 0;
  if (y < 0)
    y = 0;
  Elements rows;
  if (y > 0)
    rows.push_back(text("") | size(HEIGHT, EQUAL, y));
  Elements cols;
  if (x > 0)
    cols.push_back(text("") | size(WIDTH, EQUAL, x));
  cols.push_back(std::move(content));
  rows.push_back(hbox(std::move(cols)));
  return vbox(std::move(rows));
}

struct AppState {
  Generator generator;
  int page{0}; // 0 setup, 1 generate, 2 integrate
  int tab{0};

  std::string prefix{"data"};
  std::string input_src;
  std::string answer_src;
  std::string setup_message;

  int selected{0};
  int selected_id{0};
  int left_scroll{0};
  int right_scroll{0};
  bool popup_open{false};
  int popup_index{0};
  int popup_x{0};
  int popup_y{0};
  bool dragging{false};
  int drag_row{-1};
  int drag_target{0};
  bool delete_mode{false};
  std::set<int> delete_sel;

  Dialog dialog{Dialog::None};
  int dialog_choice{0};
  bool edit_creating{false};
  int edit_id{0};
  std::string field_name;
  std::string field_count;
  std::string field_opts;
  std::string dialog_error;

  std::string pending_name;
  std::string pending_opts;
  std::size_t pending_count{0};

  std::string target;
  std::string save_label{"save"};
  std::string target_suggestion;
  bool exported{false};
  std::string page_message;
};

struct Views {
  Component prefix_in;
  Component input_in;
  Component answer_in;
  Component browse_input;
  Component browse_answer;
  Component compile;
  Component target_in;
  Component browse_target;
  Component save;
  Component edit_name;
  Component edit_count;
  Component edit_opts;
  Component edit_ok;
  Component edit_cancel;
  Component popup_kill;
  Component popup_rerun;
  Component popup_rerun_all;
  Component popup;
  Component group_add;
  Component group_remove;
  Component group_cancel;
  Component group_delete;
};

int group_at_row(const Snapshot &snap, int row) {
  if (row < 0 || row >= static_cast<int>(snap.groups.size()))
    return 0;
  return snap.groups[static_cast<std::size_t>(row)].id;
}

const GroupView *find_group(const Snapshot &snap, int id) {
  for (const GroupView &g : snap.groups)
    if (g.id == id)
      return &g;
  return nullptr;
}

Element status_cell(PointStatus status, int width) {
  Element cell = text(fit_cells(status_name(status),
                                static_cast<std::size_t>(std::max(4, width))));
  switch (status) {
  case PointStatus::Done:
    return cell | color(Color::Green);
  case PointStatus::InputError:
  case PointStatus::Crashed:
    return cell | color(Color::Red);
  case PointStatus::Running:
    return cell | color(Color::Yellow);
  default:
    return cell | color(Color::GrayDark);
  }
}

Element view_setup(AppState &state, Views &views) {
  const Setup &setup = state.generator.setup();
  Elements rows;
  rows.push_back(text("Setup") | bold);
  rows.push_back(hbox({text("config.toml  ") | color(Color::GrayDark),
                       text(path_text(setup.config_path))}));
  rows.push_back(hbox({text("base         ") | color(Color::GrayDark),
                       text(path_text(setup.base))}));
  rows.push_back(hbox({text("threads      ") | color(Color::GrayDark),
                       text(digits_of(setup.threads))}));
  rows.push_back(separator());
  rows.push_back(hbox({text("prefix       ") | color(Color::GrayDark),
                       views.prefix_in->Render() | flex}));
  rows.push_back(
      hbox({text("input source ") | color(Color::GrayDark),
            views.input_in->Render() | flex, views.browse_input->Render()}));
  rows.push_back(
      hbox({text(fit_cells("answer (opt)", 13)) | color(Color::GrayDark),
            views.answer_in->Render() | flex, views.browse_answer->Render()}));
  rows.push_back(separator());
  rows.push_back(text("input generator: reads --seed <u64> [opts], writes data "
                      "to stdout"));
  rows.push_back(text("answer generator: reads the input on stdin, writes the "
                      "answer to stdout") |
                 color(Color::GrayDark));
  rows.push_back(text("leave the answer source empty to generate .in only") |
                 color(Color::GrayDark));
  rows.push_back(text("both are built with -std=c++17, no probe injection") |
                 color(Color::GrayDark));
  rows.push_back(separator());
  rows.push_back(state.setup_message.empty()
                     ? text("")
                     : text(state.setup_message) | color(Color::Red));
  rows.push_back(hbox({filler(), views.compile->Render()}));
  return vbox(std::move(rows)) | borderLight;
}

Element view_generate(AppState &state, const Snapshot &snap, int term_w,
                      int term_h, Views &views) {
  const int panel_inner = std::max(3, term_h - 8);
  const int point_total = static_cast<int>(snap.points.size());
  const int left_h = std::max(1, panel_inner - 1);
  int right_h = std::max(1, panel_inner - 3);
  if (point_total > right_h)
    right_h = std::max(1, right_h - 1);
  const bool show_hint = point_total > right_h;

  const int group_count = static_cast<int>(snap.groups.size());
  if (state.selected < 0)
    state.selected = 0;
  if (group_count > 0 && state.selected >= group_count)
    state.selected = group_count - 1;
  if (state.left_scroll < 0)
    state.left_scroll = 0;
  const int max_left = std::max(0, group_count - left_h);
  if (state.left_scroll > max_left)
    state.left_scroll = max_left;

  const int point_count = static_cast<int>(snap.points.size());
  const int max_right = std::max(0, point_count - right_h);
  if (state.right_scroll < 0)
    state.right_scroll = 0;
  if (state.right_scroll > max_right)
    state.right_scroll = max_right;

  constexpr std::size_t kLeftWidth = 22;

  std::string left_title;
  if (state.dragging) {
    left_title = "#" + digits_of(static_cast<std::size_t>(state.drag_row + 1)) +
                 "->" +
                 digits_of(static_cast<std::size_t>(state.drag_target + 1));
  } else {
    left_title = "groups (" + digits_of(group_count) + ")";
    if (group_count > 0)
      left_title +=
          "  #" + digits_of(static_cast<std::size_t>(state.selected + 1));
  }

  Elements left;
  {
    Elements title_row;
    const std::size_t title_width = kLeftWidth - 6;
    std::string title_cell;
    if (state.dragging) {
      title_cell = coding::text::display_width(left_title) > title_width
                       ? fit_cells(left_title, title_width)
                       : coding::text::pad_left(left_title, title_width);
    } else {
      title_cell = fit_cells(left_title, title_width);
    }
    title_row.push_back(text(title_cell) | bold);
    if (state.delete_mode) {
      title_row.push_back(views.group_cancel->Render());
      title_row.push_back(views.group_delete->Render());
    } else {
      title_row.push_back(views.group_add->Render());
      title_row.push_back(views.group_remove->Render());
    }
    left.push_back(hbox(std::move(title_row)));
  }
  if (group_count == 0) {
    left.push_back(text(fit_cells("press a to add", kLeftWidth)) |
                   color(Color::GrayDark));
  } else {
    const int num_w = static_cast<int>(digits_of(group_count).size());
    const int last = std::min(group_count, state.left_scroll + left_h);
    for (int i = state.left_scroll; i < last; ++i) {
      const GroupView &g = snap.groups[static_cast<std::size_t>(i)];
      const std::string number =
          coding::text::pad_left(digits_of(static_cast<std::size_t>(i + 1)),
                                 static_cast<std::size_t>(num_w));
      const std::string base =
          number + " " + fit_cells(g.name, 12) + " " + digits_of(g.count);
      std::string line = base;
      if (state.delete_mode) {
        const bool checked = state.delete_sel.count(g.id) != 0;
        line = fit_cells(base, kLeftWidth - 4) + (checked ? "[x]" : "[ ]");
      }
      Element row = text(fit_cells(line, kLeftWidth));
      if (i == state.selected)
        row = row | bgcolor(Color::Blue) | color(Color::White);
      if (state.dragging && state.drag_target != state.drag_row &&
          i == state.drag_target)
        row = row | bgcolor(Color::Yellow) | color(Color::Black) | bold;
      left.push_back(row);
    }
  }

  const int right_inner =
      std::max(20, term_w - 2 - static_cast<int>(kLeftWidth) - 4);
  const int seed_width =
      std::max(8, std::min(21, right_inner - 5 - 9 - 9 - 10));
  const int status_width = std::max(6, right_inner - 5 - seed_width - 9 - 9);

  Elements right;
  const GroupView *group = find_group(snap, state.selected_id);
  if (group == nullptr) {
    right.push_back(text("no group selected") | color(Color::GrayDark));
  } else {
    right.push_back(
        text(
            fit_cells(group->name + "  count " + digits_of(group->count) +
                          "   opts " + group->opts,
                      static_cast<std::size_t>(std::max(8, right_inner - 2)))) |
        bold);
    right.push_back(separator());
    right.push_back(
        hbox({text(fit_cells("#", 5)), text(fit_cells("seed", seed_width)),
              text(fit_cells("in", 9)), text(fit_cells("ans", 9)),
              text(fit_cells("status", status_width))}));
    const int last = std::min(point_count, state.right_scroll + right_h);
    for (int i = state.right_scroll; i < last; ++i) {
      const Point &p = snap.points[static_cast<std::size_t>(i)];
      right.push_back(hbox({text(fit_cells(digits_of(i + 1), 5)),
                            text(fit_cells(std::to_string(p.seed), seed_width)),
                            text(fit_cells(human_size(p.in_size), 9)),
                            text(fit_cells(human_size(p.ans_size), 9)),
                            status_cell(p.status, status_width)}));
    }
    if (show_hint) {
      right.push_back(text("showing " + digits_of(state.right_scroll + 1) +
                           "-" + digits_of(last) + " of " +
                           digits_of(point_count) +
                           "   (wheel / PgUp / PgDn)") |
                      color(Color::GrayDark));
    }
  }

  Element body = hbox(
      {vbox(std::move(left)) |
           size(WIDTH, EQUAL, static_cast<int>(kLeftWidth) + 2) | borderLight,
       vbox(std::move(right)) | borderLight | flex});

  const std::size_t finished = snap.done + snap.failed;
  const float ratio = snap.total == 0 ? 0.0f
                                      : static_cast<float>(finished) /
                                            static_cast<float>(snap.total);
  Element footer =
      hbox({text("done " + digits_of(finished) + "/" + digits_of(snap.total)),
            text("  "), gauge(ratio) | flex});

  Element page =
      vbox({text("Generate") | bold, body | flex, separator(), footer});

  return page | borderLight;
}

Element view_integrate(AppState &state, const Snapshot &snap,
                       const IntegratePlan &plan, Views &views) {
  Elements rows;
  rows.push_back(text("Integrate") | bold);
  rows.push_back(hbox({text("points  ") | color(Color::GrayDark),
                       text(digits_of(plan.total))}));
  rows.push_back(hbox({text("done    ") | color(Color::GrayDark),
                       text(digits_of(snap.done)) | color(Color::Green)}));
  rows.push_back(hbox({text("failed  ") | color(Color::GrayDark),
                       text(digits_of(snap.failed)) |
                           color(snap.failed ? Color::Red : Color::Green)}));
  rows.push_back(hbox({text("number  ") | color(Color::GrayDark),
                       text("width " + digits_of(plan.width) + ", 1-based")}));
  rows.push_back(hbox(
      {text("content ") | color(Color::GrayDark),
       state.generator.answers_enabled()
           ? text("in + ans")
           : text("in only (no answer generator)") | color(Color::Yellow)}));
  if (plan.total > 0)
    rows.push_back(
        hbox({text("files   ") | color(Color::GrayDark),
              text(state.prefix +
                   std::string(plan.width > 1 ? plan.width - 1 : 0, '0') +
                   "1.in … " + state.prefix + digits_of(plan.total) +
                   (state.generator.answers_enabled() ? ".ans" : ".in"))}));
  rows.push_back(separator());
  rows.push_back(
      hbox({text("target  ") | color(Color::GrayDark),
            views.target_in->Render() | flex, views.browse_target->Render()}));
  rows.push_back(separator());
  if (!state.page_message.empty())
    rows.push_back(text(state.page_message) | color(Color::Red));
  if (state.exported)
    rows.push_back(text("saved. [exit] or Esc to quit") |
                   color(Color::GrayDark));
  else if (plan.total > 0 && !plan.ready)
    rows.push_back(text("some points are not finished: press s to clean up") |
                   color(Color::Yellow));
  rows.push_back(hbox({filler(), views.save->Render()}));
  return vbox(std::move(rows)) | borderLight;
}

Element view_edit_dialog(AppState &state, Views &views) {
  Elements rows;
  rows.push_back(text(state.edit_creating ? "new group" : "edit group") | bold);
  rows.push_back(separator());
  rows.push_back(hbox({text("name  ") | color(Color::GrayDark),
                       views.edit_name->Render() | flex}));
  rows.push_back(hbox({text("count ") | color(Color::GrayDark),
                       views.edit_count->Render() | flex}));
  rows.push_back(hbox({text("opts  ") | color(Color::GrayDark),
                       views.edit_opts->Render() | flex}));
  rows.push_back(separator());
  if (!state.dialog_error.empty())
    rows.push_back(text(state.dialog_error) | color(Color::Red));
  else
    rows.push_back(text("enter to confirm, esc to cancel") |
                   color(Color::GrayDark));
  rows.push_back(
      hbox({views.edit_ok->Render(), text("  "), views.edit_cancel->Render()}));
  return vbox(std::move(rows)) | borderLight | size(WIDTH, EQUAL, 60);
}

Element view_confirm_edit(AppState &state) {
  const char *items[] = {"Cancel, keep everything as it is",
                         "Reprocess the whole group"};
  Elements rows;
  rows.push_back(text("this change affects finished points") | bold);
  rows.push_back(separator());
  rows.push_back(text("name  " + state.pending_name) | color(Color::GrayDark));
  rows.push_back(text("count " + digits_of(state.pending_count)) |
                 color(Color::GrayDark));
  rows.push_back(text("opts  " + state.pending_opts) | color(Color::GrayDark));
  rows.push_back(separator());
  for (int i = 0; i < 2; ++i) {
    Element row = text(items[i]);
    if (i == state.dialog_choice)
      row = row | bgcolor(Color::Blue) | color(Color::White);
    rows.push_back(row);
  }
  return vbox(std::move(rows)) | borderLight | size(WIDTH, EQUAL, 56);
}

Element view_target_policy(AppState &state) {
  Elements rows;
  rows.push_back(text("the target folder is not empty") | bold);
  rows.push_back(separator());
  rows.push_back(text(state.target) | color(Color::GrayDark));
  rows.push_back(separator());
  const std::string items[] = {"Choose another folder", "Overwrite it",
                               "Save to " + state.target_suggestion};
  for (int i = 0; i < 3; ++i) {
    Element row = text(items[i]);
    if (i == state.dialog_choice)
      row = row | bgcolor(Color::Blue) | color(Color::White);
    rows.push_back(row);
  }
  return vbox(std::move(rows)) | borderLight | size(WIDTH, EQUAL, 60);
}

Element view_confirm_cleanup(AppState &state) {
  Elements rows;
  rows.push_back(text("some points are not finished") | bold);
  rows.push_back(separator());
  rows.push_back(text("kill their processes and remove them?") |
                 color(Color::Yellow));
  rows.push_back(separator());
  const char *items[] = {"Yes, clean up", "No, go back"};
  for (int i = 0; i < 2; ++i) {
    Element row = text(items[i]);
    if (i == state.dialog_choice)
      row = row | bgcolor(Color::Blue) | color(Color::White);
    rows.push_back(row);
  }
  return vbox(std::move(rows)) | borderLight | size(WIDTH, EQUAL, 52);
}

void open_edit(AppState &state, const Snapshot &snap, bool create) {
  state.dialog = Dialog::EditGroup;
  state.edit_creating = create;
  state.dialog_error.clear();
  if (create) {
    int n = 1;
    std::string name;
    do {
      name = "group" + std::to_string(n++);
    } while (state.generator.name_taken(name, 0));
    state.edit_id = 0;
    state.field_name = name;
    state.field_count = "5";
    state.field_opts.clear();
    return;
  }
  const GroupView *g = find_group(snap, state.selected_id);
  if (g == nullptr)
    return;
  state.edit_id = g->id;
  state.field_name = g->name;
  state.field_count = digits_of(g->count);
  state.field_opts = g->opts;
}

void submit_edit(AppState &state, const Snapshot &snap) {
  std::size_t count = 0;
  if (!parse_count(state.field_count, count)) {
    state.dialog_error = "count must be a positive integer";
    return;
  }
  if (state.field_name.empty()) {
    state.dialog_error = "name cannot be empty";
    return;
  }
  if (state.generator.name_taken(state.field_name,
                                 state.edit_creating ? 0 : state.edit_id)) {
    state.dialog_error = "name already used by another group";
    return;
  }

  if (state.edit_creating) {
    std::string error;
    const int id = state.generator.add_group(count, state.field_opts, error);
    if (id == 0) {
      state.dialog_error = error;
      return;
    }
    state.generator.rename_group(id, state.field_name, error);
    state.selected_id = id;
    state.selected =
        static_cast<int>(state.generator.snapshot(id).groups.size()) - 1;
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }

  const GroupView *g = find_group(snap, state.edit_id);
  if (g == nullptr) {
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }
  const bool name_changed = state.field_name != g->name;
  const bool count_changed = count != g->count;
  const bool opts_changed = state.field_opts != g->opts;

  if (!count_changed && !opts_changed) {
    std::string error;
    if (name_changed)
      state.generator.rename_group(g->id, state.field_name, error);
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }
  if (count > g->count && !opts_changed) {
    std::string error;
    state.generator.resize_group(g->id, count, &error);
    if (name_changed)
      state.generator.rename_group(g->id, state.field_name, error);
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }

  state.pending_name = state.field_name;
  state.pending_count = count;
  state.pending_opts = state.field_opts;
  state.dialog = Dialog::ConfirmEdit;
  state.dialog_choice = 0;
}

void apply_pending_edit(AppState &state) {
  std::string error;
  state.generator.set_opts(state.edit_id, state.pending_opts, false);
  state.generator.resize_group(state.edit_id, state.pending_count, &error);
  state.generator.rename_group(state.edit_id, state.pending_name, error);
  state.generator.rerun_group(state.edit_id, true);
  state.dialog = Dialog::None;
  state.tab = state.page;
}

void try_save(AppState &state) {
  if (state.target.empty()) {
    state.page_message = "choose a target folder first";
    return;
  }
  std::error_code ec;
  const std::filesystem::path target = std::filesystem::u8path(state.target);
  const bool exists = std::filesystem::exists(target, ec);
  const bool empty = exists ? std::filesystem::is_empty(target, ec) : true;
  if (!exists || empty) {
    std::string error;
    if (!state.generator.export_to(target, false, error)) {
      state.page_message = error;
      return;
    }
    state.exported = true;
    state.save_label = "exit";
    state.page_message.clear();
    return;
  }
  state.target_suggestion = suggest_suffix(target).string();
  state.dialog = Dialog::TargetPolicy;
  state.dialog_choice = 0;
}

void apply_target_policy(AppState &state) {
  std::string error;
  if (state.dialog_choice == 0) {
    state.target.clear();
    state.page_message = "choose another folder";
    return;
  }
  const bool overwrite = state.dialog_choice == 1;
  const std::filesystem::path target = std::filesystem::u8path(
      overwrite ? state.target : state.target_suggestion);
  if (!state.generator.export_to(target, overwrite, error)) {
    state.page_message = error;
    return;
  }
  state.exported = true;
  state.save_label = "exit";
  state.page_message.clear();
  if (!overwrite)
    state.target = target.string();
}

bool handle_key(AppState &state, const Snapshot &snap, Event event) {
  if (state.dialog == Dialog::ConfirmEdit) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp ||
        event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = state.dialog_choice == 0 ? 1 : 0;
      return true;
    }
    if (event == Event::Return) {
      if (state.dialog_choice == 1)
        apply_pending_edit(state);
      else {
        state.dialog = Dialog::None;
        state.tab = state.page;
      }
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::TargetPolicy) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp) {
      state.dialog_choice = (state.dialog_choice + 2) % 3;
      return true;
    }
    if (event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = (state.dialog_choice + 1) % 3;
      return true;
    }
    if (event == Event::Return) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      apply_target_policy(state);
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::ConfirmCleanup) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp ||
        event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = state.dialog_choice == 0 ? 1 : 0;
      return true;
    }
    if (event == Event::Return) {
      if (state.dialog_choice == 0)
        state.generator.remove_invalid();
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::EditGroup) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    return false;
  }

  if (event == Event::Escape) {
    if (state.delete_mode) {
      state.delete_mode = false;
      state.delete_sel.clear();
      return true;
    }
    if (state.popup_open) {
      state.popup_open = false;
      state.tab = state.page;
      return true;
    }
    if (state.page == 2) {
      state.page = 1;
      state.tab = 1;
      return true;
    }
    return false;
  }

  if (state.page == 2) {
    if (event == Event::Character('s')) {
      state.dialog = Dialog::ConfirmCleanup;
      state.dialog_choice = 0;
      return true;
    }
    return false;
  }

  if (state.page != 1)
    return false;

  if (state.popup_open)
    return false;

  if (event == Event::PageDown) {
    state.right_scroll += 10;
    return true;
  }
  if (event == Event::PageUp) {
    state.right_scroll -= 10;
    return true;
  }
  if (event == Event::Character('a')) {
    open_edit(state, snap, true);
    state.tab = 3;
    return true;
  }
  if (event == Event::Return) {
    if (state.delete_mode) {
      if (state.selected_id != 0) {
        if (state.delete_sel.count(state.selected_id) != 0)
          state.delete_sel.erase(state.selected_id);
        else
          state.delete_sel.insert(state.selected_id);
      }
      return true;
    }
    if (state.selected_id != 0) {
      open_edit(state, snap, false);
      state.tab = 3;
    }
    return true;
  }
  if (event == Event::Character('n')) {
    state.page = 2;
    state.tab = 2;
    return true;
  }
  if (event == Event::Character('K')) {
    state.generator.kill_all();
    return true;
  }
  if (event == Event::Character('k')) {
    state.generator.kill_group(state.selected_id);
    return true;
  }
  if (event == Event::Character('R')) {
    state.generator.rerun_all();
    return true;
  }
  if (event == Event::Character('r')) {
    state.generator.rerun_group(state.selected_id, false);
    return true;
  }
  if (event == Event::Character('d')) {
    state.generator.remove_group(state.selected_id);
    return true;
  }
  if (event == Event::ArrowUpCtrl) {
    if (state.selected_id != 0 &&
        state.generator.move_group(state.selected_id, -1)) {
      if (state.selected > 0)
        --state.selected;
    }
    return true;
  }
  if (event == Event::ArrowDownCtrl) {
    if (state.selected_id != 0 &&
        state.generator.move_group(state.selected_id, 1))
      ++state.selected;
    return true;
  }
  if (event == Event::ArrowUp) {
    if (state.selected > 0) {
      --state.selected;
      if (state.selected < static_cast<int>(snap.groups.size()))
        state.selected_id =
            snap.groups[static_cast<std::size_t>(state.selected)].id;
      return true;
    }
    return false;
  }
  if (event == Event::ArrowDown) {
    ++state.selected;
    if (state.selected < static_cast<int>(snap.groups.size()))
      state.selected_id =
          snap.groups[static_cast<std::size_t>(state.selected)].id;
    return true;
  }
  return false;
}

void write_file(const std::filesystem::path &path, const char *text) {
  std::ofstream out(path, std::ios::binary);
  out << text;
}

int selftest() {
  const std::filesystem::path root =
      std::filesystem::current_path() / ".coding" / "cg_d_selftest";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root / "src", ec);

  write_file(root / "src" / "in.cpp",
             "#include <cstdio>\n"
             "#include <cstdlib>\n"
             "#include <cstring>\n"
             "int main(int argc, char** argv) {\n"
             "  unsigned long long seed = 0; int maxv = 100;\n"
             "  for (int i = 1; i < argc; ++i) {\n"
             "    if (!std::strcmp(argv[i], \"--seed\") && i + 1 < argc)\n"
             "      seed = std::strtoull(argv[++i], nullptr, 10);\n"
             "    else if (!std::strcmp(argv[i], \"--max\") && i + 1 < argc)\n"
             "      maxv = std::atoi(argv[++i]);\n"
             "  }\n"
             "  std::printf(\"%d %d %d\\n\", 3, (int)(seed % 1000), maxv);\n"
             "  return 0;\n"
             "}\n");
  write_file(root / "src" / "ans.cpp",
             "#include <cstdio>\n"
             "int main() {\n"
             "  int n = 0, a = 0, b = 0;\n"
             "  if (std::scanf(\"%d %d %d\", &n, &a, &b) != 3) return 1;\n"
             "  std::printf(\"%d\\n\", a + b);\n"
             "  return 0;\n"
             "}\n");

  Setup setup;
  setup.base = root;
  setup.coding_dir = root / ".coding";
  setup.args = {"g++", "-std=c++17"};
  setup.threads = 4;
  setup.prefix = "data";

  const std::filesystem::path tmp = root / "tmp";
  std::filesystem::create_directories(tmp, ec);
  _putenv_s("TMP", tmp.string().c_str());
  _putenv_s("TEMP", tmp.string().c_str());

  Generator generator;
  std::atomic<int> progress_calls{0};
  generator.set_progress_callback(
      [&] { progress_calls.fetch_add(1, std::memory_order_relaxed); });
  generator.set_setup(setup);
  generator.set_sources(root / "src" / "in.cpp", root / "src" / "ans.cpp");

  std::string error;
  if (!generator.build(error)) {
    std::printf("[selftest] build failed: %s\n", error.c_str());
    return 1;
  }
  const int id = generator.add_group(5, "--max 50", error);
  if (id == 0) {
    std::printf("[selftest] add_group failed: %s\n", error.c_str());
    return 1;
  }
  for (int i = 0; i < 600; ++i) {
    const Snapshot snap = generator.snapshot(id);
    if (snap.total != 0 && snap.done + snap.failed == snap.total)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const Snapshot snap = generator.snapshot(id);
  std::printf("[selftest] total=%zu done=%zu failed=%zu\n", snap.total,
              snap.done, snap.failed);
  const IntegratePlan plan = generator.integrate_plan();
  std::printf("[selftest] progress callbacks=%d\n", progress_calls.load());
  std::printf("[selftest] ready=%d width=%zu\n", plan.ready ? 1 : 0,
              plan.width);
  if (!generator.export_to(root / "out", true, error)) {
    std::printf("[selftest] export failed: %s\n", error.c_str());
    return 1;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root / "out"))
    std::printf("[selftest] %s\n", entry.path().filename().string().c_str());

  Generator input_only;
  input_only.set_setup(setup);
  input_only.set_sources(root / "src" / "in.cpp", {});
  std::string only_error;
  if (!input_only.build(only_error)) {
    std::printf("[selftest] input-only build failed: %s\n", only_error.c_str());
    return 1;
  }
  const int only_id = input_only.add_group(3, "--max 7", only_error);
  if (only_id == 0) {
    std::printf("[selftest] input-only add_group failed: %s\n",
                only_error.c_str());
    return 1;
  }
  for (int i = 0; i < 200; ++i) {
    const Snapshot s = input_only.snapshot(only_id);
    if (s.total != 0 && s.done + s.failed == s.total)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const Snapshot only_snap = input_only.snapshot(only_id);
  const IntegratePlan only_plan = input_only.integrate_plan();
  std::printf("[selftest] input-only answers=%d total=%zu done=%zu failed=%zu "
              "ready=%d\n",
              input_only.answers_enabled() ? 1 : 0, only_snap.total,
              only_snap.done, only_snap.failed, only_plan.ready ? 1 : 0);
  if (!input_only.export_to(root / "out_in", true, only_error)) {
    std::printf("[selftest] input-only export failed: %s\n",
                only_error.c_str());
    return 1;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root / "out_in"))
    std::printf("[selftest] in-only: %s\n",
                entry.path().filename().string().c_str());

  return 0;
}

} // namespace

int run(int argc, char **argv) {
  int render_page = -1;
  int render_w = 100;
  int render_h = 18;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--selftest")
      return selftest();
    if (arg == "--render-page" && i + 1 < argc)
      render_page = std::atoi(argv[++i]);
    if (arg == "--size" && i + 1 < argc) {
      const std::string size = argv[++i];
      const std::size_t x = size.find('x');
      if (x != std::string::npos) {
        render_w = std::max(40, std::atoi(size.substr(0, x).c_str()));
        render_h = std::max(10, std::atoi(size.substr(x + 1).c_str()));
      }
    }
  }

  if (render_page >= 0) {
    AppState fake;
    Snapshot snap;
    const char *names[] = {"small", "medium", "large"};
    for (int i = 0; i < 12; ++i) {
      GroupView g;
      g.id = i + 1;
      g.name = names[i % 3];
      g.count = 3;
      g.opts = "--max 10";
      g.done = 1;
      snap.groups.push_back(g);
    }
    fake.selected = 0;
    fake.selected_id = 1;
    for (int i = 0; i < 50; ++i) {
      Point p;
      p.seed = 918273645ULL + static_cast<unsigned>(i);
      p.status = static_cast<PointStatus>(i % 6);
      p.in_size = 12;
      p.ans_size = 5;
      snap.points.push_back(p);
    }
    snap.total = 56;
    snap.done = 9;
    fake.prefix = "data";

    Setup fake_setup;
    fake_setup.config_path = "C:/problem/config.toml";
    fake_setup.base = "C:/problem";
    fake_setup.threads = 8;
    fake.generator.set_setup(fake_setup);
    fake.input_src = "C:/problem/gen.cpp";
    fake.answer_src = "C:/problem/std.cpp";
    fake.target = "C:/problem/data";
    fake.setup_message = "compiling...";

    Views views;
    const auto noop = [](const std::string &) {};
    InputOption simple;
    simple.multiline = false;
    views.prefix_in = Input(&fake.prefix, simple);
    views.input_in = Input(&fake.input_src, simple);
    views.answer_in = Input(&fake.answer_src, simple);
    views.target_in = Input(&fake.target, simple);
    views.browse_input = flat_button("browse", [noop] {});
    views.browse_answer = flat_button("browse", [noop] {});
    views.browse_target = flat_button("browse", [noop] {});
    views.compile = Button("compile and continue", [] {});
    views.save = Button("save", [] {});
    views.edit_name = Input(&fake.field_name, simple);
    views.edit_count = Input(&fake.field_count, simple);
    views.edit_opts = Input(&fake.field_opts, simple);
    views.edit_ok = flat_button("ok", [] {});
    views.edit_cancel = flat_button("cancel", [] {});
    views.group_add = flat_button("+", [] {});
    views.group_remove = flat_button("-", [] {});
    views.group_cancel = flat_button("<", [] {});
    views.group_delete = flat_button(">", [] {});

    Element page = text("");
    if (render_page == 0)
      page = view_setup(fake, views);
    else if (render_page == 1)
      page = view_generate(fake, snap, render_w, render_h, views);
    else if (render_page == 5) {
      fake.dragging = true;
      fake.drag_row = 2;
      fake.drag_target = 6;
      page = view_generate(fake, snap, render_w, render_h, views);
    } else if (render_page == 4) {
      fake.delete_mode = true;
      fake.delete_sel.insert(1);
      fake.delete_sel.insert(3);
      page = view_generate(fake, snap, render_w, render_h, views);
    } else if (render_page == 3) {
      views.popup_kill = flat_button("Kill this group", [] {});
      views.popup_rerun = flat_button("Rerun unfinished points", [] {});
      views.popup_rerun_all = flat_button("Rerun all points", [] {});
      page = dbox(
          {view_generate(fake, snap, render_w, render_h, views),
           at_position(
               vbox({text("actions") | bold, separator(),
                     views.popup_kill->Render(), views.popup_rerun->Render(),
                     views.popup_rerun_all->Render()}) |
                   borderLight | clear_under | bgcolor(Color::Black),
               12, 3)});
    } else
      page = view_integrate(fake, snap, fake.generator.integrate_plan(), views);

    Screen screen =
        Screen::Create(Dimension::Fixed(render_w), Dimension::Fixed(render_h));
    Render(screen, page);
    const std::string dump = screen.ToString();
    int line = 0;
    std::string current;
    for (std::size_t i = 0; i <= dump.size(); ++i) {
      const bool end = i == dump.size() || dump[i] == '\n';
      if (end) {
        std::printf("%2d |%s\n", line, current.c_str());
        ++line;
        current.clear();
        continue;
      }
      current.push_back(dump[i]);
    }
    return 0;
  }

  AppState state;
  Setup setup;
  setup.config_path = std::filesystem::current_path() / "config.toml";
  setup.base = std::filesystem::current_path();
  setup.coding_dir = setup.base / ".coding";
  setup.args = {"g++", "-std=c++17"};
  setup.threads = 4;

  const ConfigResult loaded = load_config(setup.config_path);
  if (loaded) {
    setup.config_path = loaded.config.config_path;
    setup.base = loaded.config.base;
    setup.coding_dir = loaded.config.coding_dir;
    setup.args = loaded.config.args;
    setup.threads = loaded.config.batch_thread_max;
  }
  state.generator.set_setup(setup);

  auto app = App::Fullscreen();
  app.TrackMouse(true);

  state.generator.set_progress_callback([&] { app.PostEvent(Event::Custom); });

  Views views;
  const auto compile_now = [&] {
    Setup updated = setup;
    updated.prefix = state.prefix;
    state.generator.set_setup(updated);
    if (state.input_src.empty()) {
      state.setup_message = "choose the input generator first";
      return;
    }
    state.generator.set_sources(state.input_src, state.answer_src);
    std::string error;
    state.setup_message = "compiling...";
    if (!state.generator.build(error)) {
      state.setup_message = error;
      return;
    }
    state.setup_message.clear();
    state.page = 1;
    state.tab = 1;
  };

  InputOption prefix_opt;
  prefix_opt.multiline = false;
  prefix_opt.on_enter = [&] {
    if (views.input_in)
      views.input_in->TakeFocus();
  };
  InputOption input_opt;
  input_opt.multiline = false;
  input_opt.on_enter = [&] {
    if (views.answer_in)
      views.answer_in->TakeFocus();
  };
  InputOption answer_opt;
  answer_opt.multiline = false;
  answer_opt.on_enter = [&] { compile_now(); };

  views.prefix_in = Input(&state.prefix, prefix_opt);
  views.input_in = Input(&state.input_src, input_opt);
  views.answer_in = Input(&state.answer_src, answer_opt);
  views.browse_input = flat_button("browse", [&] {
    const std::string picked = pick_file(L"input generator source");
    if (!picked.empty())
      state.input_src = picked;
  });
  views.browse_answer = flat_button("browse", [&] {
    const std::string picked = pick_file(L"answer generator source");
    if (!picked.empty())
      state.answer_src = picked;
  });
  views.compile = Button("compile and continue", [&] { compile_now(); });

  InputOption target_opt;
  target_opt.multiline = false;
  target_opt.on_enter = [&] { try_save(state); };
  views.target_in = Input(&state.target, target_opt);
  views.browse_target = flat_button("browse", [&] {
    const std::string picked = pick_folder(L"save the data to");
    if (!picked.empty())
      state.target = picked;
  });
  views.save = Button(&state.save_label, [&] {
    if (state.exported) {
      app.Exit();
      return;
    }
    try_save(state);
  });

  InputOption name_opt;
  name_opt.multiline = false;
  name_opt.on_enter = [&] {
    if (views.edit_count)
      views.edit_count->TakeFocus();
  };
  InputOption count_opt;
  count_opt.multiline = false;
  count_opt.on_enter = [&] {
    if (views.edit_opts)
      views.edit_opts->TakeFocus();
  };
  InputOption opts_opt;
  opts_opt.multiline = false;
  opts_opt.on_enter = [&] {
    submit_edit(state, state.generator.snapshot(state.selected_id));
  };
  views.edit_name = Input(&state.field_name, name_opt);
  views.edit_count = Input(&state.field_count, count_opt);
  views.edit_opts = Input(&state.field_opts, opts_opt);
  views.edit_ok = flat_button("ok", [&] {
    submit_edit(state, state.generator.snapshot(state.selected_id));
  });
  views.edit_cancel = flat_button("cancel", [&] {
    state.dialog = Dialog::None;
    state.tab = state.page;
  });

  const auto close_popup = [&] {
    state.popup_open = false;
    state.tab = state.page;
  };

  views.group_add = flat_button("+", [&] {
    open_edit(state, state.generator.snapshot(state.selected_id), true);
    state.tab = 3;
  });
  views.group_remove = flat_button("-", [&] {
    state.delete_mode = true;
    state.delete_sel.clear();
  });
  views.group_cancel = flat_button("<", [&] {
    state.delete_mode = false;
    state.delete_sel.clear();
  });
  views.group_delete = flat_button(">", [&] {
    const bool removed_selected =
        state.delete_sel.count(state.selected_id) != 0;
    for (int id : state.delete_sel)
      state.generator.remove_group(id);
    state.delete_sel.clear();
    state.delete_mode = false;
    if (removed_selected)
      state.selected_id = 0;
  });
  Component group_buttons = Container::Horizontal(
      {Maybe(views.group_add, [&] { return !state.delete_mode; }),
       Maybe(views.group_remove, [&] { return !state.delete_mode; }),
       Maybe(views.group_cancel, [&] { return state.delete_mode; }),
       Maybe(views.group_delete, [&] { return state.delete_mode; })});

  views.popup_kill = flat_button("Kill this group", [&] {
    close_popup();
    state.generator.kill_group(state.selected_id);
  });
  views.popup_rerun = flat_button("Rerun unfinished points", [&] {
    close_popup();
    state.generator.rerun_group(state.selected_id, false);
  });
  views.popup_rerun_all = flat_button("Rerun all points", [&] {
    close_popup();
    state.generator.rerun_group(state.selected_id, true);
  });
  views.popup = Container::Vertical(
      {views.popup_kill, views.popup_rerun, views.popup_rerun_all});

  Component setup_page = Container::Vertical(
      {views.prefix_in, views.input_in, views.answer_in, views.browse_input,
       views.browse_answer, views.compile});
  Component generate_page = Container::Vertical({group_buttons});
  Component integrate_page =
      Container::Vertical({views.target_in, views.browse_target, views.save});
  Component dialog_page = Container::Vertical(
      {views.edit_name, views.edit_count, views.edit_opts,
       Container::Horizontal({views.edit_ok, views.edit_cancel})});

  Component tabs = Container::Tab(
      {setup_page, generate_page, integrate_page, dialog_page, views.popup},
      &state.tab);

  Component keyed = CatchEvent(tabs, [&](Event event) {
    if (event.is_mouse() && state.page == 1 && state.dialog == Dialog::None) {
      const Mouse &mouse = event.mouse();
      if (mouse.button == Mouse::WheelUp || mouse.button == Mouse::WheelDown) {
        const int step = mouse.button == Mouse::WheelUp ? -3 : 3;
        if (mouse.x < 24)
          state.left_scroll += step;
        else
          state.right_scroll += step;
        return true;
      }

      const Snapshot snap = state.generator.snapshot(state.selected_id);
      const int row = state.left_scroll + (mouse.y - kGroupListTop);
      const int count = static_cast<int>(snap.groups.size());

      if (state.delete_mode && mouse.motion == Mouse::Pressed &&
          mouse.button == Mouse::Left && row >= 0 && row < count &&
          mouse.x >= kToggleLeft && mouse.x <= kToggleRight) {
        const int id = group_at_row(snap, row);
        if (id != 0) {
          if (state.delete_sel.count(id) != 0)
            state.delete_sel.erase(id);
          else
            state.delete_sel.insert(id);
          return true;
        }
      }

      if (state.dragging) {
        if (mouse.motion == Mouse::Released) {
          const int id = group_at_row(snap, state.drag_row);
          if (id != 0) {
            int from = state.drag_row;
            while (from < state.drag_target &&
                   state.generator.move_group(id, 1))
              ++from;
            while (from > state.drag_target &&
                   state.generator.move_group(id, -1))
              --from;
            state.selected = from;
            state.selected_id = id;
          }
          state.dragging = false;
          state.drag_row = -1;
          return true;
        }

        const int term_h = Terminal::Size().dimy;
        const int left_h = std::max(1, term_h - 9);
        const int max_left = std::max(0, count - left_h);
        const int top = kGroupListTop;
        const int bottom = kGroupListTop + left_h - 1;

        int target = state.left_scroll + (mouse.y - kGroupListTop);
        if (mouse.y <= top && state.left_scroll > 0) {
          --state.left_scroll;
          target -= 1;
        } else if (mouse.y >= bottom && state.left_scroll < max_left) {
          ++state.left_scroll;
          target += 1;
        }
        if (count > 0)
          state.drag_target = std::max(0, std::min(target, count - 1));
        return true;
      }

      if (mouse.motion == Mouse::Pressed &&
          (mouse.button == Mouse::Right || mouse.button == Mouse::Left)) {
        const int id = group_at_row(snap, row);
        if (id != 0) {
          state.selected = row;
          state.selected_id = id;
          if (mouse.button == Mouse::Right) {
            state.popup_open = true;
            state.popup_index = 0;
            state.popup_x = mouse.x;
            state.popup_y = mouse.y;
            state.tab = 4;
          } else {
            state.dragging = true;
            state.drag_row = row;
            state.drag_target = row;
          }
          return true;
        }
      }
      return false;
    }
    return handle_key(state, state.generator.snapshot(state.selected_id),
                      event);
  });

  Component with_exit = CatchEvent(keyed, [&](Event event) {
    if (event == Event::CtrlC)
      return true;
    if (event == Event::Escape && state.dialog == Dialog::None &&
        !state.popup_open) {
      if (state.page == 2 && state.exported) {
        app.Exit();
        return true;
      }
      if (state.page == 0 || state.page == 1) {
        app.Exit();
        return true;
      }
    }
    return false;
  });

  app.Loop(Renderer(with_exit, [&] {
    Snapshot snap = state.generator.snapshot(state.selected_id);
    if (!snap.groups.empty())
      state.selected =
          std::max(0, std::min(state.selected,
                               static_cast<int>(snap.groups.size()) - 1));
    else
      state.selected = 0;
    Element page = text("");
    if (state.page == 0)
      page = view_setup(state, views);
    else if (state.page == 1)
      page = vbox({view_generate(state, snap, Terminal::Size().dimx,
                                 Terminal::Size().dimy, views) |
                       flex,
                   text("[a]add  [d]delete  [Enter]edit  [up/down]select  "
                        "[ctrl+up/down]move  [drag]reorder  [K]kill  "
                        "[R]rerun  [n]next") |
                       color(Color::GrayDark)});
    else
      page =
          view_integrate(state, snap, state.generator.integrate_plan(), views);

    if (state.popup_open) {
      Element menu =
          vbox({text("actions") | bold, separator(), views.popup_kill->Render(),
                views.popup_rerun->Render(), views.popup_rerun_all->Render()}) |
          borderLight | clear_under | bgcolor(Color::Black);

      constexpr int kMenuWidth = 30;
      constexpr int kMenuHeight = 9;
      const Dimensions dim = Terminal::Size();
      const int x = std::max(0, std::min(state.popup_x, dim.dimx - kMenuWidth));
      const int y =
          std::max(0, std::min(state.popup_y, dim.dimy - kMenuHeight));
      return dbox({page, at_position(menu, x, y)});
    }

    if (state.dialog == Dialog::EditGroup)
      return dbox({page, view_edit_dialog(state, views) | clear_under |
                             bgcolor(Color::Black) | center});
    if (state.dialog == Dialog::ConfirmEdit)
      return dbox({page, view_confirm_edit(state) | clear_under |
                             bgcolor(Color::Black) | center});
    if (state.dialog == Dialog::TargetPolicy)
      return dbox({page, view_target_policy(state) | clear_under |
                             bgcolor(Color::Black) | center});
    if (state.dialog == Dialog::ConfirmCleanup)
      return dbox({page, view_confirm_cleanup(state) | clear_under |
                             bgcolor(Color::Black) | center});
    return page;
  }));

  state.generator.shutdown();
  return 0;
}

} // namespace datagen
} // namespace coding

#include "screen_internal.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace coding {
namespace datagen {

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
  Elements footer_items;
  footer_items.push_back(
      text("done " + digits_of(finished) + "/" + digits_of(snap.total)));
  footer_items.push_back(text("  "));
  footer_items.push_back(gauge(ratio) | flex);
  if (!snap.last_error.empty()) {
    footer_items.push_back(text("  last: " + snap.last_error) |
                           color(Color::Red));
  }
  Element footer = hbox(std::move(footer_items));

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
                   "1.in ... " + state.prefix + digits_of(plan.total) +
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

} // namespace datagen
} // namespace coding

#include "datagen/screen.hpp"

#include "screen_internal.hpp"

#include "ftxui/component/screen_interactive.hpp"
#include "ftxui/screen/screen.hpp"
#include "io/config.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace coding {
namespace datagen {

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

  if (render_page >= 0)
    return render_page_preview(render_page, render_w, render_h);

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

  state.input_src = load_source_cache(setup, false);
  state.answer_src = load_source_cache(setup, true);

  auto app = App::Fullscreen();
  app.TrackMouse(true);

  state.generator.set_progress_callback([&] { app.PostEvent(Event::Custom); });

  Views views;
  const auto compile_now = [&] {
    Setup updated = setup;
    updated.prefix = state.prefix;
    state.generator.set_setup(updated);
    save_source_cache(setup, false, state.input_src);
    save_source_cache(setup, true, state.answer_src);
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
    const std::string picked = pick_file(L"input generator source",
                                         browse_start(setup, state.input_src));
    if (!picked.empty()) {
      state.input_src = picked;
      save_source_cache(setup, false, picked);
    }
  });
  views.browse_answer = flat_button("browse", [&] {
    const std::string picked = pick_file(L"answer generator source",
                                         browse_start(setup, state.answer_src));
    if (!picked.empty()) {
      state.answer_src = picked;
      save_source_cache(setup, true, picked);
    }
  });
  views.compile = Button("compile and continue", [&] { compile_now(); });

  InputOption target_opt;
  target_opt.multiline = false;
  target_opt.on_enter = [&] { try_save(state); };
  views.target_in = Input(&state.target, target_opt);
  views.browse_target = flat_button("browse", [&] {
    const std::string picked = pick_folder(L"save the data to", setup.base);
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

#include "batch_ui/app.hpp"

#include "app/folder_picker.hpp"
#include "base/color.hpp"
#include "batch_ui/controller.hpp"
#include "batch_ui/views.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/screen_interactive.hpp"
#include "ftxui/dom/elements.hpp"
#include "io/config.hpp"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <iostream>

namespace coding {
namespace batch_ui {

int run(int argc, char **argv) {
  (void)argc;
  (void)argv;

  const ConfigResult loaded =
      load_config(std::filesystem::current_path() / "config.toml");
  if (!loaded) {
    std::fprintf(stderr, "cg_b: %s\n",
                 loaded.message.empty() ? "cannot load config.toml"
                                        : loaded.message.c_str());
    return 1;
  }
  return run(loaded.config);
}

int run(const AppConfig &config,
        const std::filesystem::path &initial_cases_dir) {
  ::SetConsoleOutputCP(CP_UTF8);
  color::install();

  // app::pick_folder uses IFileOpenDialog, which needs an initialized COM
  // apartment on this thread.
  ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

  if (!initial_cases_dir.empty())
    app::remember_batch_dir(config, initial_cases_dir);

  auto app = ftxui::App::Fullscreen();
  app.TrackMouse(true);

  Controller controller(config, app);
  controller.initialize();
  Views views = build_views(controller);

  bool first_frame = true;
  bool blank_frame = false;
  auto build_page = [&]() -> ftxui::Element {
    if (first_frame) {
      first_frame = false;
      // FTXUI's startup handshake sends a DECRQSS probe (DCS "$q q") and
      // conhost, which does not implement it, echoes the payload as ordinary
      // text: the cursor would then sit 4 columns into the first frame, whose
      // last row wraps and scrolls the console by one row. Every later
      // incremental frame would be off by that row. Home the cursor first; it
      // also covers terminals where the alternate screen did not take effect.
      std::cout << "\x1b[2J\x1b[H" << std::flush;
    }
    if (blank_frame) {
      // One empty frame erases every cell and leaves FTXUI's own model blank,
      // so the frame right after it rewrites the whole screen. Going through
      // the normal draw path keeps FTXUI's cursor bookkeeping intact.
      blank_frame = false;
      app.PostEvent(ftxui::Event::Custom);
      return ftxui::text("");
    }
    controller.poll();
    return ftxui::dbox({
        views.root->Render(),
        view_toast(controller) |
            ftxui::size(ftxui::WIDTH, ftxui::LESS_THAN, 70) |
            ftxui::align_right,
    });
  };

  auto page = ftxui::Renderer(views.root, build_page);

  // `Ctrl+R`: wipe the console and draw every cell again.
  //
  // FTXUI only writes the cells that changed since its previous frame, so once
  // the terminal and FTXUI's model disagree the stale cells stay on screen.
  // Clearing the terminal and forcing one blank frame resets both sides, and
  // the next frame paints everything.
  auto repaint = [&] {
    std::cout << "\x1b[2J\x1b[H" << std::flush;
    blank_frame = true;
    app.PostEvent(ftxui::Event::Custom);
  };

  // The single-line text field that owns the keyboard, or null when a button
  // does.
  const auto focused_input = [&views]() -> ftxui::Component {
    if (views.source_input->Focused())
      return views.source_input;
    if (views.cases_input->Focused())
      return views.cases_input;
    if (views.time_input->Focused())
      return views.time_input;
    if (views.memory_input->Focused())
      return views.memory_input;
    if (views.threads_input->Focused())
      return views.threads_input;
    return nullptr;
  };

  auto keyed = ftxui::CatchEvent(page, [&](ftxui::Event event) {
    if (event == ftxui::Event::CtrlC) {
      app.Exit();
      return true;
    }

    if (event.is_mouse()) {
      if (controller.mouse_in_right(event))
        views.right->TakeFocus();
      return controller.handle_mouse(event);
    }

    // Recovery key: it must work even while a left-pane input owns the focus,
    // otherwise a broken screen could not be repaired from there.
    if (event == ftxui::Event::CtrlR) {
      repaint();
      return true;
    }

    if (ftxui::Component field = focused_input()) {
      // Left/Right at either end of the text is *not* consumed by the field, so
      // the event reaches the enclosing Horizontal containers, which read it as
      // "move the focus": Right would land on [browse], Left would come back.
      // Deliver those keys to the field ourselves and swallow them, so the
      // cursor simply stays put at the boundary.
      if (event == ftxui::Event::ArrowLeft ||
          event == ftxui::Event::ArrowRight ||
          event == ftxui::Event::ArrowLeftCtrl ||
          event == ftxui::Event::ArrowRightCtrl ||
          event == ftxui::Event::ArrowLeftAlt ||
          event == ftxui::Event::ArrowRightAlt) {
        field->OnEvent(event);
        return true;
      }
      // A single-line field has no use for these, and letting them through
      // makes the focus jump to a sibling field while a path is being typed.
      if (event == ftxui::Event::ArrowUp || event == ftxui::Event::ArrowDown ||
          event == ftxui::Event::PageUp || event == ftxui::Event::PageDown) {
        return true;
      }
      // Everything else (characters, Home/End, Backspace, Tab) is the field's
      // business.
      return false;
    }

    // While the left pane (its buttons) owns the focus, single-letter
    // shortcuts must not steal characters.
    if (views.left->Focused())
      return false;

    if (event == ftxui::Event::Character('q') &&
        controller.state().mode != RightMode::Browse) {
      app.Exit();
      return true;
    }

    return controller.handle_key(event);
  });

  app.Loop(keyed);

  controller.shutdown();
  ::CoUninitialize();
  return 0;
}

} // namespace batch_ui
} // namespace coding

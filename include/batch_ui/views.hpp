#ifndef BATCH_UI_VIEWS_HPP
#define BATCH_UI_VIEWS_HPP

// FTXUI components and pure element rendering for the batch page.
//
// Component tree (implemented in views.cpp/app.cpp):
//
//   left_rows = Container::Vertical({
//       source_row, cases_row, runtime_rows, apply_row
//   });
//   left = Renderer(left_rows, [&] { return view_left(...); });
//   right = Renderer([&] { return view_right(...); }); // focusable hit area
//   root = Container::Horizontal({left, right});
//
// The Renderer wrapper is important: the custom view functions call each
// child component's Render(), while the Container keeps focus/event routing
// intact. The right pane is custom-drawn; its click targets are hit-tested by
// Controller using the boxes captured with ftxui::reflect().

#include "batch_ui/state.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/dom/elements.hpp"

namespace coding {
namespace batch_ui {

// Rows reserved by each right-pane layout outside its scrollable body. The
// controller's scroll/page calculations must use these same constants.
inline constexpr int kRunChromeRows = 2;     // topbar + progress
inline constexpr int kBrowseChromeRows = 1;  // browse head
inline constexpr int kCompileChromeRows = 2; // title + separator

class Controller;

struct Views {
  // Left Options components.
  ftxui::Component source_input;
  ftxui::Component source_browse;
  ftxui::Component cases_input;
  ftxui::Component cases_browse;
  ftxui::Component time_input;
  ftxui::Component memory_input;
  ftxui::Component threads_input;
  ftxui::Component apply;

  // Focus/event containers.
  ftxui::Component left;
  ftxui::Component right;
  ftxui::Component root;
};

// Builds all components and fills Views::left/right/root.
Views build_views(Controller &controller);

// The left pane is a fixed fraction of the terminal, clamped for small/large
// windows. The right pane gets the rest.
int left_pane_width(int terminal_width);

// Element renderers. Controller::state().hit is updated by reflect() in the
// right-pane functions.
ftxui::Element view_left(Controller &controller, Views &views);
ftxui::Element view_right(Controller &controller, int width, int height);

ftxui::Element view_run(Controller &controller, int width, int height);
ftxui::Element view_browse(Controller &controller, int width, int height);
ftxui::Element view_compile_error(Controller &controller, int width,
                                  int height);
ftxui::Element view_no_cases(Controller &controller, int width, int height);
ftxui::Element view_loading(Controller &controller, int width, int height);
ftxui::Element view_empty();

ftxui::Element view_topbar(Controller &controller);
ftxui::Element view_case_list(Controller &controller, int width, int height);
ftxui::Element view_progress(Controller &controller);
ftxui::Element view_browse_head(Controller &controller);
ftxui::Element view_toast(Controller &controller);

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_VIEWS_HPP

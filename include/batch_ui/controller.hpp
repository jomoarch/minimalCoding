#ifndef BATCH_UI_CONTROLLER_HPP
#define BATCH_UI_CONTROLLER_HPP

// UI controller for the batch FTXUI page.
//
// Responsibilities:
//   - own AppConfig, Kernel, UiState;
//   - parse/apply Options and run Kernel::refresh() on a worker;
//   - start/stop the kernel run, poll snapshots, freeze progress after stop;
//   - handle right-pane keys/mouse using the hit boxes written by views;
//   - open the case browser and prepare the WA document;
//   - save outputs with copy semantics.
//
// It does not render anything and does not construct FTXUI components.

#include "batch/kernel.hpp"
#include "batch/wa_view.hpp"
#include "batch_ui/async.hpp"
#include "batch_ui/state.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/component/screen_interactive.hpp"
#include "io/config.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace coding {
namespace batch_ui {

class Controller {
public:
  Controller(AppConfig config, ftxui::ScreenInteractive &screen);
  ~Controller();
  Controller(const Controller &) = delete;
  Controller &operator=(const Controller &) = delete;

  // Fill source/cases/runtime fields and start the periodic ticker.
  // Does not apply/compile; the first user action is [apply].
  void initialize();

  // Called from the root Renderer every frame. Polls the async refresh,
  // refreshes Snapshot-derived state, expires toast, and checks kernel phase.
  // Must be called on the FTXUI main thread.
  void poll();

  // Return true when the event is consumed. The app should only call these
  // when the right pane has focus (except mouse, which decides by hit boxes).
  bool handle_key(const ftxui::Event &event);
  bool handle_mouse(const ftxui::Event &event);
  bool mouse_in_right(const ftxui::Event &event) const;

  // ---- left pane actions -------------------------------------------------
  void apply_options();
  void browse_source();
  void browse_cases();

  // ---- run / save --------------------------------------------------------
  void toggle_run();   // [run] / [kill]
  void save_outputs(); // s

  // ---- right pane --------------------------------------------------------
  void select_case(int delta);
  void page_cases(int delta); // moves case_scroll only, not selected_case
  void open_case();
  void close_browse();
  void step_browse_case(int delta);
  void step_browse_focus(int delta);
  void scroll_browse(int delta);
  void scroll_compile(int delta);

  // ---- data / rendering --------------------------------------------------
  const AppConfig &config() const;
  batch::Kernel &kernel();
  const batch::Kernel &kernel() const;
  const std::vector<batch::Case> &cases() const;
  UiState &state();
  const UiState &state() const;

  bool browse_is_wa() const;
  const batch::wa::Document *browse_document() const;
  batch::wa::View make_browse_view(int width, int height) const;

  bool busy() const; // refreshing, saving, running, or kernel not idle
  bool can_apply() const;
  bool can_run() const;
  bool can_browse() const;
  bool can_save() const;

  void shutdown();

private:
  batch::Options build_options(std::string &error) const;
  void start_refresh();
  void complete_refresh(const batch::RefreshResult &result);
  void refresh_snapshot();
  void update_from_snapshot();
  void start_run();
  void stop_run();
  void do_save();
  std::filesystem::path suggest_save_dir() const;

  void rebuild_browse_document();
  bool case_is_wa(std::size_t index) const;
  void set_toast(std::string text);
  void post_redraw();
  void clamp_selection();
  void update_left_status();

  AppConfig config_;
  ftxui::ScreenInteractive &screen_;
  batch::Kernel kernel_;
  UiState state_;
  std::vector<batch::Case> cases_;
  AsyncRefresh refresh_;
  Ticker ticker_;

  std::optional<batch::wa::Document> browse_doc_;
  std::size_t browse_doc_case_{static_cast<std::size_t>(-1)};

  std::chrono::steady_clock::time_point last_click_time_{};
  int last_click_case_{-1};

  bool initialized_{false};
  bool shutdown_{false};
};

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_CONTROLLER_HPP

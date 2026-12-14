#ifndef BATCH_UI_STATE_HPP
#define BATCH_UI_STATE_HPP

// UI state for the FTXUI batch page.
//
// This header is intentionally UI-only: it owns display state and a cached
// Kernel snapshot, but it never performs process/filesystem/compile work.
// All actions live in Controller; all rendering lives in views/wa_render.

#include "batch/kernel.hpp"
#include "ftxui/screen/box.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace coding {
namespace batch_ui {

enum class RightMode {
  Empty,        // before the first apply: the right pane is blank
  Loading,      // apply is in progress (fingerprints/compile/scan)
  CompileError, // CE: show compile_text, scrollable
  NoCases,      // scan succeeded with zero cases, or the cases folder is bad
  Run,          // normal running/finished mode with case list
  Browse        // one case is open
};

enum class RunStatus {
  Ready,   // apply succeeded, no run started yet
  Running, // kernel.start() is active
  Finish   // normal finish or stopped
};

struct BrowseState {
  std::size_t case_index{0};
  int focus{0}; // index into wa::Document::changes
  int top{-1};  // long-layout scroll; -1 == center focus
  bool is_wa{false};
};

// Hit boxes captured during rendering with ftxui::reflect().
// The Controller uses these for custom mouse hit-testing on the right pane.
// Left-side Input/Button components handle their own mouse events.
struct HitBoxes {
  ftxui::Box left_pane{};
  ftxui::Box right_pane{};
  ftxui::Box run_button{};
  ftxui::Box case_list{};
  ftxui::Box progress{};
  ftxui::Box compile_area{};
  ftxui::Box diff_area{};
  ftxui::Box prev_case{};
  ftxui::Box next_case{};

  void reset() { *this = HitBoxes{}; }
};

struct UiState {
  // ---- left Options -------------------------------------------------------
  std::string source_text;
  std::string cases_text;
  std::string time_limit_text;
  std::string memory_limit_text;
  std::string threads_text;
  std::string source_status;
  bool source_error{false};
  std::string cases_status;
  bool cases_error{false};

  // ---- right pane ---------------------------------------------------------
  RightMode mode{RightMode::Empty};
  std::string loading_message{"checking..."};
  std::string compile_text;
  int compile_scroll{0};
  std::string no_cases_message;

  std::size_t selected_case{0};
  int case_scroll{0};

  RunStatus run_status{RunStatus::Ready};
  bool progress_frozen{false};
  std::size_t frozen_done{0};

  bool refreshing{false};
  bool saving{false};

  std::string toast;
  std::chrono::steady_clock::time_point toast_until{};

  BrowseState browse;

  // ---- kernel cache -------------------------------------------------------
  batch::Snapshot snapshot;
  batch::RefreshResult refresh;
  std::filesystem::path resolved_source;
  std::uint64_t last_revision{0};

  HitBoxes hit;
};

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_STATE_HPP

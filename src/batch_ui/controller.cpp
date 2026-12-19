#include "batch_ui/controller.hpp"

#include "app/folder_picker.hpp"
#include "base/text.hpp"
#include "batch_ui/dialogs.hpp"
#include "batch_ui/theme.hpp"
#include "batch_ui/views.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/screen/terminal.hpp"

#include <algorithm>
#include <cstddef>
#include <ctime>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

namespace coding {
namespace batch_ui {

namespace {

constexpr std::size_t kMebibyte = 1024u * 1024u;
constexpr std::size_t kDefaultTimeLimitMs = 1000;
constexpr std::size_t kDefaultMemoryMb = 256;
constexpr std::size_t kDefaultThreads = 4;
constexpr std::size_t kMaxThreads = 64;
constexpr auto kToastLifetime = std::chrono::milliseconds(2500);
constexpr auto kDoubleClickWindow = std::chrono::milliseconds(400);

bool parse_uint(std::string_view text, std::size_t &out) {
  if (text.empty())
    return false;
  std::size_t value = 0;
  for (const char c : text) {
    if (c < '0' || c > '9')
      return false;
    if (value > 100000000u)
      return false;
    value = value * 10 + static_cast<std::size_t>(c - '0');
  }
  out = value;
  return true;
}

int case_rows_visible() {
  return std::max(1, ftxui::Terminal::Size().dimy - kRunChromeRows);
}

int browse_body_height() {
  return std::max(1, ftxui::Terminal::Size().dimy - kBrowseChromeRows);
}

int browse_body_width() {
  const int term_w = ftxui::Terminal::Size().dimx;
  return std::max(16, term_w - left_pane_width(term_w) - 1);
}

int compile_rows_visible() {
  return std::max(1, ftxui::Terminal::Size().dimy - kCompileChromeRows);
}

int count_lines(const std::string &text) {
  int lines = 1;
  for (const char c : text) {
    if (c == '\n')
      ++lines;
  }
  return lines;
}

// ftxui::Event::mouse() is not const-qualified; copying the event keeps the
// public controller API const-correct.
ftxui::Mouse mouse_of(const ftxui::Event &event) {
  ftxui::Event copy = event;
  return copy.mouse();
}

} // namespace

Controller::Controller(AppConfig config, ftxui::ScreenInteractive &screen)
    : config_(std::move(config)), screen_(screen), refresh_(kernel_, screen_),
      ticker_(screen_) {}

Controller::~Controller() { shutdown(); }

void Controller::initialize() {
  if (initialized_)
    return;
  initialized_ = true;

  state_.source_text = default_source_path(config_).u8string();
  state_.cases_text = default_cases_path(config_).u8string();

  const long long time_limit =
      config_.time_limit.count() > 0
          ? static_cast<long long>(config_.time_limit.count())
          : static_cast<long long>(kDefaultTimeLimitMs);
  state_.time_limit_text = std::to_string(time_limit);

  const std::size_t memory = config_.memory_limit_bytes > 0
                                 ? config_.memory_limit_bytes
                                 : kDefaultMemoryMb * kMebibyte;
  state_.memory_limit_text = std::to_string(memory / kMebibyte);

  const std::size_t threads =
      config_.batch_thread_max > 0
          ? std::min<std::size_t>(config_.batch_thread_max, kMaxThreads)
          : kDefaultThreads;
  state_.threads_text = std::to_string(threads);

  state_.source_status.clear();
  state_.source_error = false;
  state_.cases_status.clear();
  state_.cases_error = false;
  state_.mode = RightMode::Empty;
  state_.run_status = RunStatus::Ready;

  ticker_.start();
}

void Controller::poll() {
  if (shutdown_)
    return;

  batch::RefreshResult result;
  if (refresh_.poll(result))
    complete_refresh(result);

  update_from_snapshot();
  // Clamp even when the kernel revision is unchanged: a terminal resize can
  // invalidate case_scroll without producing a new snapshot.
  clamp_selection();

  if (!state_.toast.empty() &&
      std::chrono::steady_clock::now() >= state_.toast_until)
    state_.toast.clear();
}

void Controller::refresh_snapshot() {
  state_.snapshot = kernel_.snapshot();
  state_.last_revision = state_.snapshot.revision;
}

void Controller::update_from_snapshot() {
  // The ticker calls poll() ~20 times per second. Most of those polls happen
  // while the kernel has not changed anything, so avoid copying every result.
  if (kernel_.revision() == state_.last_revision)
    return;

  refresh_snapshot();

  if (state_.mode == RightMode::Run || state_.mode == RightMode::Browse) {
    if (state_.snapshot.running)
      state_.run_status = RunStatus::Running;
    else if (state_.run_status == RunStatus::Running)
      state_.run_status = RunStatus::Finish;
  }
}

// ---------------------------------------------------------------- keys/mouse

bool Controller::handle_key(const ftxui::Event &event) {
  UiState &s = state_;

  switch (s.mode) {
  case RightMode::CompileError: {
    const int page = compile_rows_visible();
    if (event == ftxui::Event::ArrowUp) {
      scroll_compile(-1);
      return true;
    }
    if (event == ftxui::Event::ArrowDown) {
      scroll_compile(1);
      return true;
    }
    if (event == ftxui::Event::PageUp) {
      scroll_compile(-page);
      return true;
    }
    if (event == ftxui::Event::PageDown) {
      scroll_compile(page);
      return true;
    }
    if (event == ftxui::Event::Home) {
      s.compile_scroll = 0;
      post_redraw();
      return true;
    }
    if (event == ftxui::Event::End) {
      s.compile_scroll = std::numeric_limits<int>::max() / 2;
      scroll_compile(0);
      return true;
    }
    return false;
  }

  case RightMode::Browse: {
    const int page = std::max(1, browse_body_height() - 3);
    if (event == ftxui::Event::Escape) {
      close_browse();
      return true;
    }
    if (event == ftxui::Event::ArrowLeft) {
      step_browse_case(-1);
      return true;
    }
    if (event == ftxui::Event::ArrowRight) {
      step_browse_case(1);
      return true;
    }
    if (event == ftxui::Event::Tab) {
      step_browse_focus(1);
      return true;
    }
    if (event == ftxui::Event::TabReverse) {
      step_browse_focus(-1);
      return true;
    }
    if (event == ftxui::Event::ArrowUp) {
      scroll_browse(-1);
      return true;
    }
    if (event == ftxui::Event::ArrowDown) {
      scroll_browse(1);
      return true;
    }
    if (event == ftxui::Event::PageUp) {
      scroll_browse(-page);
      return true;
    }
    if (event == ftxui::Event::PageDown) {
      scroll_browse(page);
      return true;
    }
    if (event == ftxui::Event::Character('s') ||
        event == ftxui::Event::Character('S')) {
      save_outputs();
      return true;
    }
    return false;
  }

  case RightMode::Run: {
    const int page = case_rows_visible();
    if (event == ftxui::Event::ArrowUp) {
      select_case(-1);
      return true;
    }
    if (event == ftxui::Event::ArrowDown) {
      select_case(1);
      return true;
    }
    if (event == ftxui::Event::PageUp) {
      page_cases(-page);
      return true;
    }
    if (event == ftxui::Event::PageDown) {
      page_cases(page);
      return true;
    }
    if (event == ftxui::Event::Home) {
      s.selected_case = 0;
      clamp_selection();
      post_redraw();
      return true;
    }
    if (event == ftxui::Event::End) {
      const std::size_t total = s.snapshot.results.size();
      s.selected_case = total == 0 ? 0 : total - 1;
      clamp_selection();
      post_redraw();
      return true;
    }
    if (event == ftxui::Event::Return) {
      open_case();
      return true;
    }
    if (event == ftxui::Event::Character('r') ||
        event == ftxui::Event::Character('R')) {
      toggle_run();
      return true;
    }
    if (event == ftxui::Event::Character('s') ||
        event == ftxui::Event::Character('S')) {
      save_outputs();
      return true;
    }
    return false;
  }

  case RightMode::Empty:
  case RightMode::Loading:
  case RightMode::NoCases:
    break;
  }
  return false;
}

bool Controller::handle_mouse(const ftxui::Event &event) {
  if (!event.is_mouse())
    return false;

  const ftxui::Mouse mouse = mouse_of(event);
  UiState &s = state_;

  const bool pressed = mouse.motion == ftxui::Mouse::Pressed &&
                       mouse.button == ftxui::Mouse::Left;
  const bool wheel = mouse.button == ftxui::Mouse::WheelUp ||
                     mouse.button == ftxui::Mouse::WheelDown;
  const int step = mouse.button == ftxui::Mouse::WheelUp ? -3 : 3;

  if (pressed && s.mode == RightMode::Run &&
      s.hit.run_button.Contain(mouse.x, mouse.y)) {
    toggle_run();
    return true;
  }

  if (s.mode == RightMode::Browse) {
    if (pressed) {
      if (s.hit.prev_case.Contain(mouse.x, mouse.y)) {
        step_browse_case(-1);
        return true;
      }
      if (s.hit.next_case.Contain(mouse.x, mouse.y)) {
        step_browse_case(1);
        return true;
      }
    }
    if (wheel && s.hit.diff_area.Contain(mouse.x, mouse.y)) {
      scroll_browse(step);
      return true;
    }
    return false;
  }

  if (s.mode == RightMode::CompileError && wheel &&
      s.hit.compile_area.Contain(mouse.x, mouse.y)) {
    scroll_compile(step);
    return true;
  }

  if (s.mode == RightMode::Run) {
    if (wheel && s.hit.case_list.Contain(mouse.x, mouse.y)) {
      page_cases(step);
      return true;
    }
    if (pressed && s.hit.case_list.Contain(mouse.x, mouse.y)) {
      const int total = static_cast<int>(s.snapshot.results.size());
      const int row = mouse.y - s.hit.case_list.y_min;
      const int index = s.case_scroll + row;
      if (index < 0 || index >= total)
        return false;

      s.selected_case = static_cast<std::size_t>(index);
      const auto now = std::chrono::steady_clock::now();
      const bool double_click = last_click_case_ == index &&
                                now - last_click_time_ < kDoubleClickWindow;
      last_click_time_ = now;
      last_click_case_ = index;
      if (double_click) {
        last_click_case_ = -1;
        open_case();
      }
      post_redraw();
      return true;
    }
  }

  return false;
}

bool Controller::mouse_in_right(const ftxui::Event &event) const {
  if (!event.is_mouse())
    return false;
  const ftxui::Mouse mouse = mouse_of(event);
  return state_.hit.right_pane.Contain(mouse.x, mouse.y);
}

// -------------------------------------------------------------- left actions

void Controller::browse_source() {
  const std::filesystem::path current =
      state_.source_text.empty() ? std::filesystem::path()
                                 : std::filesystem::u8path(state_.source_text);
  std::filesystem::path picked;
  std::string error;
  if (!pick_source_file(config_, current, picked, error)) {
    if (!error.empty())
      set_toast(error);
    return;
  }
  state_.source_text = picked.u8string();
  remember_source_dir(config_, picked);
  state_.source_status.clear();
  state_.source_error = false;
  post_redraw();
}

void Controller::browse_cases() {
  const std::filesystem::path current =
      state_.cases_text.empty() ? std::filesystem::path()
                                : std::filesystem::u8path(state_.cases_text);
  std::filesystem::path picked;
  std::string error;
  if (!pick_cases_folder(config_, current, picked, error)) {
    if (!error.empty())
      set_toast(error);
    return;
  }
  state_.cases_text = picked.u8string();
  app::remember_batch_dir(config_, picked);
  state_.cases_status.clear();
  state_.cases_error = false;
  post_redraw();
}

void Controller::apply_options() {
  if (state_.refreshing || state_.saving || state_.snapshot.running) {
    set_toast("busy: wait for the current operation");
    return;
  }

  std::string error;
  const batch::Options options = build_options(error);
  if (!error.empty()) {
    state_.source_status = error;
    state_.source_error = true;
    set_toast(error);
    return;
  }

  if (!kernel_.apply(options, error)) {
    state_.source_status = error;
    state_.source_error = true;
    set_toast(error);
    return;
  }

  state_.source_status = "checking...";
  state_.source_error = false;
  state_.cases_status = "...";
  state_.cases_error = false;
  start_refresh();
}

batch::Options Controller::build_options(std::string &error) const {
  batch::Options options;
  options.base = config_.base;
  options.config_path = config_.config_path;
  options.coding_dir = config_.coding_dir;
  options.build_dir = config_.build_dir;
  options.cache_path = config_.cache_path;
  options.work_dir = config_.work_dir;
  options.output_dir = config_.batch_output;
  options.args = config_.args;
  options.inject_header.clear(); // batch builds the raw program

  const std::string source(text::trim(state_.source_text));
  const std::string cases(text::trim(state_.cases_text));
  const std::string time_text(text::trim(state_.time_limit_text));
  const std::string memory_text(text::trim(state_.memory_limit_text));
  const std::string threads_text(text::trim(state_.threads_text));

  try {
    if (!source.empty())
      options.source = std::filesystem::u8path(source);
    if (!cases.empty())
      options.cases_dir = std::filesystem::u8path(cases);
  } catch (...) {
    error = "invalid path";
    return options;
  }

  if (cases.empty()) {
    error = "choose a cases folder";
    return options;
  }

  std::size_t time_ms = 0;
  if (!parse_uint(time_text, time_ms) || time_ms == 0) {
    error = "time limit must be a positive number";
    return options;
  }

  std::size_t memory_mb = 0;
  if (!parse_uint(memory_text, memory_mb) || memory_mb == 0) {
    error = "memory limit must be a positive number";
    return options;
  }

  std::size_t threads = 0;
  if (!parse_uint(threads_text, threads) || threads < 1 ||
      threads > kMaxThreads) {
    error = "max threads must be 1..64";
    return options;
  }

  options.time_limit =
      std::chrono::milliseconds(static_cast<long long>(time_ms));
  options.memory_limit = memory_mb * kMebibyte;
  options.threads = threads;
  return options;
}

void Controller::start_refresh() {
  if (refresh_.busy()) {
    set_toast("a refresh is already running");
    return;
  }

  const RightMode previous = state_.mode;
  state_.refreshing = true;
  state_.mode = RightMode::Loading;
  state_.loading_message = "checking...";

  if (!refresh_.start()) {
    state_.refreshing = false;
    state_.mode = previous;
    set_toast("cannot start the refresh");
    return;
  }

  browse_doc_.reset();
  browse_doc_case_ = static_cast<std::size_t>(-1);
  post_redraw();
}

void Controller::complete_refresh(const batch::RefreshResult &result) {
  state_.refresh = result;
  state_.refreshing = false;
  refresh_snapshot();
  cases_ = kernel_.cases();
  update_left_status();

  if (!result.compile.ok) {
    state_.mode = RightMode::CompileError;
    state_.compile_text = result.compile.message;
    state_.compile_scroll = 0;
    state_.cases_status.clear();
    state_.cases_error = false;
    post_redraw();
    return;
  }

  if (!result.scan.ok) {
    state_.mode = RightMode::NoCases;
    state_.no_cases_message =
        result.scan.message.empty() ? "cases not found" : result.scan.message;
    post_redraw();
    return;
  }

  if (result.scan.cases == 0) {
    state_.mode = RightMode::NoCases;
    state_.no_cases_message = "No cases found in " + state_.cases_text;
    post_redraw();
    return;
  }

  state_.mode = RightMode::Run;
  state_.no_cases_message.clear();
  state_.compile_text.clear();
  state_.compile_scroll = 0;

  if (result.compiled || result.scanned) {
    // The kernel drops the previous results when it recompiles or rescans.
    state_.run_status = RunStatus::Ready;
    state_.progress_frozen = false;
    state_.frozen_done = 0;
  }

  clamp_selection();
  browse_doc_.reset();
  browse_doc_case_ = static_cast<std::size_t>(-1);
  post_redraw();
}

void Controller::update_left_status() {
  const batch::RefreshResult &result = state_.refresh;

  if (result.compile.ok) {
    state_.source_error = false;
    state_.source_status = compile_status_text(
        result.compile, result.compiled && result.compile.rebuilt);
  } else {
    state_.source_error = true;
    state_.source_status = result.error == batch::ErrorKind::SourceNotFound
                               ? "source not found"
                               : "compile failed";
  }

  if (!result.compile.ok) {
    state_.cases_status.clear();
    state_.cases_error = false;
    return;
  }

  if (result.scan.ok) {
    state_.cases_error = false;
    state_.cases_status = scan_status_text(result.scan);
  } else {
    state_.cases_error = true;
    state_.cases_status = result.error == batch::ErrorKind::CasesNotFound
                              ? "folder not found"
                              : "scan failed";
  }
}

// ------------------------------------------------------------------- run/save

void Controller::toggle_run() {
  if (state_.snapshot.running) {
    stop_run();
    return;
  }
  start_run();
}

void Controller::start_run() {
  if (!can_run()) {
    if (state_.mode != RightMode::Run)
      set_toast("apply first");
    else if (state_.snapshot.running)
      set_toast("already running");
    else
      set_toast("cannot run: check the options and apply again");
    return;
  }

  std::string error;
  if (!kernel_.start({}, error)) {
    set_toast(error.empty() ? "cannot start the run" : error);
    return;
  }

  state_.progress_frozen = false;
  state_.frozen_done = 0;
  state_.run_status = RunStatus::Running;
  state_.mode = RightMode::Run;
  refresh_snapshot();
  post_redraw();
}

void Controller::stop_run() {
  if (!state_.snapshot.running)
    return;
  state_.frozen_done = state_.snapshot.done;
  state_.progress_frozen = true;
  kernel_.stop();
  // poll() flips this to Finish once the kernel reports !running.
  state_.run_status = RunStatus::Running;
  set_toast("stopping...");
  post_redraw();
}

void Controller::save_outputs() {
  if (state_.refreshing || state_.saving || state_.snapshot.running) {
    set_toast("busy: wait for the current operation");
    return;
  }
  if (state_.snapshot.done == 0) {
    set_toast("run first");
    return;
  }
  if (config_.batch_output.empty()) {
    set_toast("no [batch].output in config.toml");
    return;
  }
  do_save();
}

void Controller::do_save() {
  state_.saving = true;
  const std::filesystem::path dir = suggest_save_dir();
  const batch::SaveInfo info = kernel_.save_to(dir);
  state_.saving = false;
  refresh_snapshot();

  if (info.ok) {
    std::string name;
    try {
      name = dir.filename().u8string();
    } catch (...) {
      name = dir.string();
    }
    set_toast("saved " + std::to_string(info.count) + " .out -> " + name);
  } else {
    set_toast(info.message.empty() ? "save failed" : info.message);
  }
  post_redraw();
}

std::filesystem::path Controller::suggest_save_dir() const {
  const std::time_t now =
      std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm local{};
  localtime_s(&local, &now);
  char stamp[32]{};
  std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &local);
  return config_.batch_output / stamp;
}

// --------------------------------------------------------------- right pane

void Controller::select_case(int delta) {
  const int total = static_cast<int>(state_.snapshot.results.size());
  if (total <= 0)
    return;
  int next = static_cast<int>(state_.selected_case) + delta;
  next = std::max(0, std::min(next, total - 1));
  state_.selected_case = static_cast<std::size_t>(next);
  post_redraw();
}

void Controller::page_cases(int delta) {
  const int total = static_cast<int>(state_.snapshot.results.size());
  const int visible = case_rows_visible();
  const int max_scroll = std::max(0, total - visible);
  state_.case_scroll =
      std::max(0, std::min(state_.case_scroll + delta, max_scroll));
  post_redraw();
}

void Controller::open_case() {
  if (!can_browse()) {
    if (state_.snapshot.running)
      set_toast("cannot browse while running");
    return;
  }

  const int total = static_cast<int>(state_.snapshot.results.size());
  if (total <= 0)
    return;

  if (static_cast<int>(state_.selected_case) >= total)
    state_.selected_case = static_cast<std::size_t>(total - 1);

  state_.browse.case_index = state_.selected_case;
  state_.browse.focus = 0;
  state_.browse.top = -1;
  state_.browse.is_wa = case_is_wa(state_.browse.case_index);
  state_.mode = RightMode::Browse;
  rebuild_browse_document();
  post_redraw();
}

void Controller::close_browse() {
  state_.selected_case = state_.browse.case_index;
  state_.browse.top = -1;
  state_.mode = RightMode::Run;
  browse_doc_.reset();
  browse_doc_case_ = static_cast<std::size_t>(-1);
  post_redraw();
}

void Controller::step_browse_case(int delta) {
  const int total = static_cast<int>(state_.snapshot.results.size());
  if (total <= 0)
    return;
  const int next = static_cast<int>(state_.browse.case_index) + delta;
  if (next < 0 || next >= total)
    return;

  state_.browse.case_index = static_cast<std::size_t>(next);
  state_.browse.focus = 0;
  state_.browse.top = -1;
  state_.browse.is_wa = case_is_wa(state_.browse.case_index);
  rebuild_browse_document();
  post_redraw();
}

void Controller::step_browse_focus(int delta) {
  if (!browse_doc_ || browse_doc_->changes.empty())
    return;
  const int count = static_cast<int>(browse_doc_->changes.size());
  int focus = (state_.browse.focus + delta) % count;
  if (focus < 0)
    focus += count;
  state_.browse.focus = focus;
  state_.browse.top = -1; // recentre on the new focus
  post_redraw();
}

void Controller::scroll_browse(int delta) {
  if (!browse_doc_)
    return;
  const batch::wa::View view =
      make_browse_view(browse_body_width(), browse_body_height());
  if (!view.scrollable)
    return;
  const int max_top = std::max(0, view.total_rows - browse_body_height());
  state_.browse.top = std::clamp(view.top + delta, 0, max_top);
  post_redraw();
}

void Controller::scroll_compile(int delta) {
  const int lines = count_lines(state_.compile_text);
  const int visible = compile_rows_visible();
  const int max_scroll = std::max(0, lines - visible);
  const int next = state_.compile_scroll + delta;
  state_.compile_scroll = std::max(0, std::min(next, max_scroll));
  post_redraw();
}

// ------------------------------------------------------------ data/render

const AppConfig &Controller::config() const { return config_; }

batch::Kernel &Controller::kernel() { return kernel_; }

const batch::Kernel &Controller::kernel() const { return kernel_; }

const std::vector<batch::Case> &Controller::cases() const { return cases_; }

UiState &Controller::state() { return state_; }

const UiState &Controller::state() const { return state_; }

bool Controller::browse_is_wa() const {
  return state_.browse.is_wa && browse_doc_.has_value();
}

const batch::wa::Document *Controller::browse_document() const {
  return browse_doc_ ? &*browse_doc_ : nullptr;
}

batch::wa::View Controller::make_browse_view(int width, int height) const {
  if (!browse_doc_)
    return {};

  batch::wa::Window window;
  window.width = width;
  window.height = height;
  window.context = 2;
  window.focus = state_.browse.focus;
  window.top = state_.browse.top;
  return batch::wa::render(*browse_doc_, window);
}

bool Controller::busy() const {
  return state_.refreshing || state_.saving || state_.snapshot.running ||
         kernel_.phase() != batch::Phase::Idle;
}

bool Controller::can_apply() const { return !busy(); }

bool Controller::can_run() const {
  if (state_.mode != RightMode::Run)
    return false;
  if (state_.refreshing || state_.saving)
    return false;
  if (state_.snapshot.running || state_.snapshot.dirty)
    return false;
  if (state_.snapshot.results.empty())
    return false;
  return kernel_.compiled() && kernel_.scanned();
}

bool Controller::can_browse() const {
  return state_.mode == RightMode::Run && !state_.refreshing &&
         !state_.saving && !state_.snapshot.running &&
         !state_.snapshot.results.empty();
}

bool Controller::can_save() const {
  return !state_.refreshing && !state_.saving && !state_.snapshot.running &&
         state_.snapshot.done > 0 && !config_.batch_output.empty();
}

void Controller::shutdown() {
  if (shutdown_)
    return;
  shutdown_ = true;
  ticker_.stop();
  kernel_.stop();
  refresh_.wait();
}

// ---------------------------------------------------------------- internals

void Controller::rebuild_browse_document() {
  browse_doc_.reset();
  browse_doc_case_ = static_cast<std::size_t>(-1);

  if (!state_.browse.is_wa)
    return;

  const std::size_t index = state_.browse.case_index;
  browse_doc_ = batch::wa::prepare(kernel_.read_expected(index),
                                   kernel_.read_output(index));
  browse_doc_case_ = index;
}

bool Controller::case_is_wa(std::size_t index) const {
  if (index >= state_.snapshot.results.size())
    return false;
  return state_.snapshot.results[index].verdict == batch::Verdict::WrongAnswer;
}

void Controller::set_toast(std::string message) {
  state_.toast = std::move(message);
  state_.toast_until = std::chrono::steady_clock::now() + kToastLifetime;
  post_redraw();
}

void Controller::post_redraw() {
  if (!shutdown_)
    screen_.PostEvent(ftxui::Event::Custom);
}

void Controller::clamp_selection() {
  const int total = static_cast<int>(state_.snapshot.results.size());
  if (total <= 0) {
    state_.selected_case = 0;
    state_.case_scroll = 0;
    return;
  }
  if (static_cast<int>(state_.selected_case) >= total)
    state_.selected_case = static_cast<std::size_t>(total - 1);

  const int max_scroll = std::max(0, total - case_rows_visible());
  state_.case_scroll = std::max(0, std::min(state_.case_scroll, max_scroll));
}

} // namespace batch_ui
} // namespace coding

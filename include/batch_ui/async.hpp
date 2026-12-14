#ifndef BATCH_UI_ASYNC_HPP
#define BATCH_UI_ASYNC_HPP

// UI-side asynchronous helpers. The kernel stays synchronous; the FTXUI main
// loop must never call Kernel::refresh() directly (compile can take seconds).

#include "batch/kernel.hpp"
#include "ftxui/component/screen_interactive.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <thread>

namespace coding {
namespace batch_ui {

class AsyncRefresh {
public:
  AsyncRefresh(batch::Kernel &kernel, ftxui::ScreenInteractive &screen);
  ~AsyncRefresh();
  AsyncRefresh(const AsyncRefresh &) = delete;
  AsyncRefresh &operator=(const AsyncRefresh &) = delete;

  // Starts Kernel::refresh() on a worker. Returns false if already busy or if
  // a future could not be created. The worker posts Event::Custom after done.
  bool start();

  bool busy() const;

  // Non-blocking. Returns true once and fills `out` when the worker finished.
  // After this returns true, start() may be called again.
  bool poll(batch::RefreshResult &out);

  // Used by shutdown/app teardown; waits for an in-flight refresh.
  void wait();

private:
  batch::Kernel &kernel_;
  ftxui::ScreenInteractive &screen_;
  std::future<batch::RefreshResult> future_;
  std::atomic<bool> busy_{false};
};

// Posts Event::Custom at a fixed interval. The renderer calls
// Controller::poll() so running progress, a completed refresh, toast expiry,
// etc. can be observed even when the user is not pressing keys.
class Ticker {
public:
  Ticker(ftxui::ScreenInteractive &screen,
         std::chrono::milliseconds interval = std::chrono::milliseconds(50));
  ~Ticker();
  Ticker(const Ticker &) = delete;
  Ticker &operator=(const Ticker &) = delete;

  // Starts the posting thread. Call after Controller::initialize or before
  // App::Loop; PostEvent may be called before Loop and will be queued.
  void start();
  void stop();

private:
  ftxui::ScreenInteractive &screen_;
  std::chrono::milliseconds interval_;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_ASYNC_HPP

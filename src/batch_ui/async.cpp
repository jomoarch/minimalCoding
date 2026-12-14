#include "batch_ui/async.hpp"

#include "ftxui/component/event.hpp"

#include <utility>

namespace coding {
namespace batch_ui {

AsyncRefresh::AsyncRefresh(batch::Kernel &kernel,
                           ftxui::ScreenInteractive &screen)
    : kernel_(kernel), screen_(screen) {}

AsyncRefresh::~AsyncRefresh() { wait(); }

bool AsyncRefresh::start() {
  if (busy_.exchange(true))
    return false;
  if (future_.valid())
    future_ = {};
  try {
    future_ = std::async(std::launch::async, [this] {
      batch::RefreshResult result = kernel_.refresh();
      // The worker never touches UiState; it only asks for a redraw.
      screen_.PostEvent(ftxui::Event::Custom);
      return result;
    });
  } catch (...) {
    busy_ = false;
    return false;
  }
  return true;
}

bool AsyncRefresh::busy() const { return busy_.load(); }

bool AsyncRefresh::poll(batch::RefreshResult &out) {
  if (!busy_.load() || !future_.valid())
    return false;
  if (future_.wait_for(std::chrono::milliseconds(0)) !=
      std::future_status::ready)
    return false;
  out = future_.get();
  future_ = {};
  busy_ = false;
  return true;
}

void AsyncRefresh::wait() {
  if (!future_.valid())
    return;
  future_.wait();
  future_ = {};
  busy_ = false;
}

Ticker::Ticker(ftxui::ScreenInteractive &screen,
               std::chrono::milliseconds interval)
    : screen_(screen), interval_(interval) {}

Ticker::~Ticker() { stop(); }

void Ticker::start() {
  if (thread_.joinable())
    return;
  stop_ = false;
  thread_ = std::thread([this] {
    while (!stop_.load()) {
      std::this_thread::sleep_for(interval_);
      if (stop_.load())
        break;
      screen_.PostEvent(ftxui::Event::Custom);
    }
  });
}

void Ticker::stop() {
  if (!thread_.joinable())
    return;
  stop_ = true;
  thread_.join();
}

} // namespace batch_ui
} // namespace coding

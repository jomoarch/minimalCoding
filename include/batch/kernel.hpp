#ifndef APP_BATCH_KERNEL_HPP
#define APP_BATCH_KERNEL_HPP

// batch kernel:
// maintain status and handle batch operation events.
// It does not involve any interface and does not load configuration files.

#include "process/runner_single.hpp"

#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace coding {
namespace batch {

enum class Verdict {
  Pending,
  Running,
  Accepted,
  WrongAnswer,
  Unchecked, // without expected answer, only check whether run normally
  TimeLimitExceeded,
  MemoryLimitExceeded,
  RuntimeError,
  Killed,
  Skipped,
  SystemError
};
const char *verdict_name(Verdict verdict);
bool verdict_finished(Verdict verdict);

struct Options {
  std::filesystem::path base;
  std::filesystem::path config_path;
  std::filesystem::path coding_dir;
  std::filesystem::path build_dir;
  std::filesystem::path cache_path;
  std::filesystem::path work_dir;

  std::filesystem::path source;
  std::filesystem::path cases_dir;
  std::filesystem::path output_dir;

  std::vector<std::string> args;
  std::filesystem::path inject_header;

  std::chrono::milliseconds time_limit{1000};
  std::size_t memory_limit{std::size_t{256} * 1024 * 1024};
  std::size_t threads{4};
};

struct Case {
  std::string name;
  std::filesystem::path input;
  std::filesystem::path expected;
  bool has_expected{false};
};

struct CaseResult {
  Verdict verdict{Verdict::Pending};
  std::chrono::milliseconds cpu{0};
  std::size_t memory{0};
  std::uintmax_t output_bytes{0};
  std::string note;
};

struct Snapshot {
  std::vector<CaseResult> results;
  std::size_t total{0};
  std::size_t done{0};
  std::size_t accepted{0};
  std::size_t unchecked{0};
  std::chrono::milliseconds max_cpu{0};
  std::size_t max_memory{0};
  bool running{false};
  bool compiled{false};
  std::uintmax_t exe_size{0};
  std::string compile_message;
};

struct DiffLine {
  enum class Kind { Same, Ans, Out };
  Kind kind{Kind::Same};
  std::size_t ans_line{0};
  std::size_t out_line{0};
  std::string text;
};

struct Diff {
  std::vector<DiffLine> lines;
  std::vector<std::size_t> hunks; // the started index of each diff
  std::size_t changed_lines{0};
  bool identical{true};
  bool truncated{false};
};

Diff compute_diff(const std::string &expected, const std::string &actual);

enum class Event {
  Compiled,
  Scanned,
  CaseStarted,
  CaseFinished,
  RunFinished,
  Saved
};

class Kernel {
public:
  Kernel();
  ~Kernel();
  Kernel(const Kernel &) = delete;
  Kernel &operator=(const Kernel &) = delete;

  // refuse apply while running
  bool apply(const Options &options, std::string &error);
  Options options() const;

  bool compile(std::string &error);
  bool up_to_date() const;
  bool compiled() const;
  std::filesystem::path exe() const;
  std::uintmax_t exe_size() const;

  bool scan(std::string &error);
  std::vector<Case> cases() const;

  // order is empty = all cases
  bool start(const std::vector<int> &order, std::string &error);
  void stop();
  bool running() const;
  Snapshot snapshot() const;

  std::string read_output(std::size_t index) const;
  const Diff *diff_of(std::size_t index);

  bool save_to(const std::filesystem::path &dir, std::string &error);

  void set_event_callback(std::function<void(Event)> callback);

private:
  void worker();
  void join_workers();
  void emit(Event event);
  std::filesystem::path out_path(std::size_t index) const;
  void register_job(std::size_t index, HANDLE job);
  void unregister_job(std::size_t index);

  mutable std::mutex m_;
  Options options_;
  std::vector<Case> cases_;
  std::vector<CaseResult> results_;
  std::filesystem::path out_dir_;
  std::filesystem::path exe_;
  std::filesystem::path source_;
  std::filesystem::file_time_type source_stamp_{};
  std::uintmax_t source_size_{0};
  bool compiled_{false};
  std::string compile_message_;

  std::vector<std::thread> workers_;
  std::vector<int> order_;
  std::atomic<std::size_t> next_{0};
  std::atomic<bool> stopping_{false};
  std::atomic<int> alive_{0};
  bool running_{false};
  std::map<std::size_t, HANDLE> jobs_;
  std::uint64_t epoch_{0};

  int diff_case_{-1};
  std::uint64_t diff_epoch_{0};
  Diff diff_cache_;

  std::function<void(Event)> callback_;
};

} // namespace batch
} // namespace coding

#endif // APP_BATCH_KERNEL_HPP

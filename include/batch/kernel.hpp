#ifndef APP_BATCH_KERNEL_HPP
#define APP_BATCH_KERNEL_HPP

// batch kernel:
// maintain status and handle batch operation events.
// It does not involve any interface and does not load configuration files.
//
// Incremental model:
//   apply(options)  -- validate and store options only; cheap.
//   refresh()       -- hash source/cases, compile/scan only what changed.
// refresh() is synchronous and is intended to be called from the UI's worker.
// compile/scan/start/save are serialized by an internal Phase.

#include "batch/diff.hpp"
#include "batch/export.hpp"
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
BATCH_CORE_API const char *verdict_name(Verdict verdict);
BATCH_CORE_API bool verdict_finished(Verdict verdict);

enum class ErrorKind {
  None,
  InvalidOptions,
  Busy,
  SourceNotFound,
  CompileFailed,
  CasesNotFound,
  ScanFailed,
  NotCompiled,
  NotScanned,
  NoCases,
  SaveFailed,
  SystemError
};

enum class Phase { Idle, Checking, Compiling, Scanning, Running };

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

struct CompileInfo {
  bool ok{false};
  bool rebuilt{false};
  std::chrono::milliseconds time{0};
  std::uintmax_t exe_size{0};
  std::string reason;
  std::string message;
  std::filesystem::path source;
};

struct ScanInfo {
  bool ok{false};
  std::size_t cases{0};
  std::size_t with_expected{0};
  std::size_t without_expected{0};
  std::string message;
};

struct SaveInfo {
  bool ok{false};
  std::size_t count{0};
  std::filesystem::path dir;
  std::string message;
};

struct RefreshResult {
  bool ok{false};
  ErrorKind error{ErrorKind::None};
  std::string message;

  // What the current options/contents changed,
  // compared with the last successful refresh.
  bool source_changed{false};
  bool cases_changed{false};
  bool runtime_changed{false};

  // Whether this refresh actually performed the operation.
  bool compiled{false};
  bool scanned{false};

  CompileInfo compile;
  ScanInfo scan;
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
  bool scanned{false};
  bool dirty{false};
  Phase phase{Phase::Idle};
  std::uint64_t revision{0};

  std::chrono::milliseconds run_wall{0};
  bool cancelled{false};

  // done counts finished results. stop() makes running cases Killed, so a UI
  // that must not advance its progress bar should freeze its own value when
  // cancelled becomes true instead of deriving progress from this snapshot.

  CompileInfo compile;
  ScanInfo scan;
  SaveInfo saved;
  std::filesystem::path resolved_source;

  // Kept for convenience / compatibility with simple consumers.
  std::uintmax_t exe_size{0};
  std::string compile_message;
};

enum class Event {
  CompileStarted,
  Compiled,
  ScanStarted,
  Scanned,
  RunStarted,
  CaseStarted,
  CaseFinished,
  RunFinished,
  Stopped,
  Saved
};

class BATCH_CORE_API Kernel {
public:
  Kernel();
  ~Kernel();
  Kernel(const Kernel &) = delete;
  Kernel &operator=(const Kernel &) = delete;

  // Cheap: validates and stores options. Refuses while busy/running.
  bool apply(const Options &options, std::string &error);
  Options options() const;

  // Hashes the source and cases, then compiles/scans only what changed.
  // Refuses while running or while another refresh is in progress.
  RefreshResult refresh();

  bool compiled() const;
  bool scanned() const;
  Phase phase() const;
  bool running() const;
  std::uint64_t revision() const;

  std::filesystem::path exe() const;
  std::uintmax_t exe_size() const;
  std::filesystem::path resolved_source() const;
  std::vector<Case> cases() const;

  // Order is empty = all cases.
  bool start(const std::vector<int> &order, std::string &error);
  void stop();

  Snapshot snapshot() const;
  std::string read_output(std::size_t index) const;
  std::string read_expected(std::size_t index) const;
  const Diff *diff_of(std::size_t index);

  // Copies every produced .out into dir; keeps the originals browsable.
  SaveInfo save_to(const std::filesystem::path &dir);

  void set_event_callback(std::function<void(Event)> callback);

private:
  void bump_locked();
  void emit(Event event);
  void clear_results_locked();
  void clear_scan_locked();
  void reset_result_stats_locked();
  void add_result_stats_locked(const CaseResult &result);
  void remove_result_stats_locked(const CaseResult &result);
  void recompute_result_stats_locked();
  std::filesystem::path out_path(std::size_t index) const;
  void register_job(std::size_t index, HANDLE job);
  void unregister_job(std::size_t index);
  void join_workers();
  void worker();

  mutable std::mutex m_;
  Options options_;
  std::vector<Case> cases_;
  std::vector<CaseResult> results_;
  std::filesystem::path out_dir_;
  std::filesystem::path exe_;
  std::filesystem::path source_;
  std::filesystem::path resolved_source_;
  bool compiled_{false};
  bool scanned_{false};
  bool dirty_{false};

  CompileInfo compile_info_;
  ScanInfo scan_info_;
  SaveInfo save_info_;
  std::string compile_message_;

  // Fingerprints of the last successful compile/scan.
  std::string source_fingerprint_;
  std::string cases_fingerprint_;
  bool have_source_fingerprint_{false};
  bool have_cases_fingerprint_{false};
  bool pending_runtime_changed_{false};

  Phase phase_{Phase::Idle};
  std::uint64_t revision_{0};

  // Cached aggregates over results_, maintained as worker results change.
  std::size_t done_{0};
  std::size_t accepted_{0};
  std::size_t unchecked_{0};
  std::chrono::milliseconds max_cpu_{0};
  std::size_t max_memory_{0};

  std::chrono::steady_clock::time_point run_started_{};
  std::chrono::milliseconds run_wall_{0};
  bool cancelled_{false};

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

// Self-check for the batch kernel: compile, incremental refresh, run, diff,
// copy-save, stop, CE and missing paths.
#include "batch/kernel.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace {

using namespace coding::batch;
namespace fs = std::filesystem;

int failures = 0;

void check(bool condition, const char *what) {
  if (!condition) {
    std::printf("[FAIL] %s\n", what);
    ++failures;
  } else {
    std::printf("[ ok ] %s\n", what);
  }
}

void write_file(const fs::path &path, const std::string &text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
}

Options make_options(const fs::path &root) {
  Options options;
  options.base = root;
  options.config_path = root / "config.toml";
  options.coding_dir = root / ".coding";
  options.build_dir = options.coding_dir / "build";
  options.cache_path = options.coding_dir / "cache";
  options.work_dir = options.coding_dir / "work";
  options.source = root / "src";
  options.cases_dir = root / "tests";
  options.output_dir = root / "saved";
  options.args = {"g++", "-std=c++17", "-O2"};
  options.time_limit = std::chrono::milliseconds(300);
  options.memory_limit = 256 * 1024 * 1024;
  options.threads = 4;
  return options;
}

} // namespace

int main() {
  const fs::path root = fs::current_path() / ".coding" / "batch_kernel_test";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root / "src", ec);
  fs::create_directories(root / "tests", ec);
  fs::create_directories(root / "tmp", ec);
  _putenv_s("TMP", (root / "tmp").string().c_str());
  _putenv_s("TEMP", (root / "tmp").string().c_str());
  write_file(root / "config.toml", "");

  const std::string good_source =
      "#include <cstdio>\n"
      "int main() {\n"
      "  long long n = 0;\n"
      "  if (std::scanf(\"%lld\", &n) != 1) return 1;\n"
      "  if (n < 0) return 2;\n"
      "  volatile long long x = 0;\n"
      "  for (long long i = 0; i < n; ++i) x += i;\n"
      "  std::printf(\"%lld\\n\", x);\n"
      "  return 0;\n"
      "}\n";
  write_file(root / "src" / "a.cpp", good_source);
  write_file(root / "tests" / "1.in", "5\n");
  write_file(root / "tests" / "1.ans", "11\n");             // WA (sum = 10)
  write_file(root / "tests" / "2.in", "100000000000000\n"); // TLE
  write_file(root / "tests" / "2.ans", "0\n");
  write_file(root / "tests" / "3.in", "-1\n"); // RE
  write_file(root / "tests" / "3.ans", "0\n");
  write_file(root / "tests" / "4.in", "5\n"); // Unchecked

  Options options = make_options(root);
  Kernel kernel;
  std::string error;
  check(kernel.apply(options, error), "apply");
  check(kernel.phase() == Phase::Idle, "phase idle after apply");
  check(kernel.snapshot().dirty, "options dirty after apply");
  check(!kernel.start({}, error), "start before refresh rejected");

  RefreshResult first = kernel.refresh();
  check(first.ok, "first refresh ok");
  check(first.source_changed, "first refresh source_changed");
  check(first.cases_changed, "first refresh cases_changed");
  check(first.compiled && first.compile.ok, "first refresh compiled");
  check(first.compile.exe_size > 0, "compiled exe size");
  check(first.scanned && first.scan.ok, "first refresh scanned");
  check(first.scan.cases == 4, "four cases scanned");
  check(first.scan.with_expected == 3, "three expected cases");
  check(first.scan.without_expected == 1, "one unchecked case");
  check(kernel.compiled() && kernel.scanned(), "compiled/scanned flags");
  check(!kernel.snapshot().dirty, "clean after refresh");

  {
    const Snapshot snap = kernel.snapshot();
    check(snap.scanned && snap.compiled, "snapshot compile/scan");
    check(snap.scan.cases == 4, "snapshot case count");
    check(!snap.running && !snap.cancelled, "snapshot idle");
    check(snap.compile.ok && snap.compile.source == root / "src" / "a.cpp",
          "snapshot resolved source");
    check(snap.exe_size == snap.compile.exe_size, "snapshot exe size");
    check(snap.revision == kernel.revision(), "snapshot revision matches");
  }

  check(kernel.read_expected(0) == "11\n", "read_expected");
  check(kernel.read_expected(3).empty(), "read_expected missing");

  RefreshResult second = kernel.refresh();
  check(second.ok, "second refresh ok");
  check(!second.source_changed && !second.cases_changed && !second.compiled &&
            !second.scanned,
        "second refresh no work");
  check(!second.runtime_changed, "second refresh no runtime change");

  // Runtime-only change must not compile or scan.
  options.time_limit = std::chrono::milliseconds(500);
  check(kernel.apply(options, error), "apply runtime change");
  RefreshResult runtime = kernel.refresh();
  check(runtime.ok && runtime.runtime_changed, "runtime change reported");
  check(!runtime.compiled && !runtime.scanned, "runtime change no work");
  options.time_limit = std::chrono::milliseconds(300);
  check(kernel.apply(options, error), "apply runtime reset");
  kernel.refresh();

  // Same-name/same-size/same-mtime case edit must still be detected.
  const fs::path answer_path = root / "tests" / "1.ans";
  const auto answer_time = fs::last_write_time(answer_path);
  write_file(answer_path, "10\n");
  fs::last_write_time(answer_path, answer_time, ec);
  check(kernel.apply(options, error), "apply after case edit");
  RefreshResult cases_changed = kernel.refresh();
  check(cases_changed.ok && cases_changed.cases_changed,
        "case content edit detected");
  check(cases_changed.scanned && !cases_changed.compiled,
        "case edit rescans only");

  // Same-name/same-size/same-mtime source edit must still be detected.
  const fs::path source_path = root / "src" / "a.cpp";
  const auto source_time = fs::last_write_time(source_path);
  std::string edited = good_source;
  const std::size_t at = edited.find("x += i");
  check(at != std::string::npos, "source edit needle");
  edited.replace(at, 6, "x -= i");
  check(edited.size() == good_source.size(), "source edit same size");
  write_file(source_path, edited);
  fs::last_write_time(source_path, source_time, ec);
  check(kernel.apply(options, error), "apply after source edit");
  RefreshResult source_changed = kernel.refresh();
  check(source_changed.ok && source_changed.source_changed,
        "source content edit detected");
  check(source_changed.compiled && !source_changed.scanned,
        "source edit compiles only");
  check(kernel.snapshot().done == 0, "source edit clears old results");

  // Restore the original source; compile again.
  write_file(source_path, good_source);
  fs::last_write_time(source_path, source_time, ec);
  kernel.apply(options, error);
  kernel.refresh();

  // Restore the WA answer changed above, so the run has a real WA case.
  write_file(answer_path, "11\n");
  fs::last_write_time(answer_path, answer_time, ec);
  kernel.apply(options, error);
  kernel.refresh();

  // Run all cases.
  check(kernel.start({}, error), "start");
  while (kernel.running())
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const Snapshot snap = kernel.snapshot();
  check(!snap.running, "run finished");
  check(snap.done == 4, "four cases done");
  check(snap.unchecked == 1, "one unchecked");
  check(snap.run_wall.count() > 0, "run wall available");
  check(snap.max_cpu.count() > 0, "max cpu recorded");

  const Diff *diff = kernel.diff_of(0);
  check(diff != nullptr && !diff->identical, "WA diff");
  check(!kernel.read_expected(0).empty(), "expected text available");
  check(!kernel.read_output(0).empty(), "output text available");

  // Copy save: both saved and original must still exist.
  const fs::path saved = root / "saved_copy";
  SaveInfo save = kernel.save_to(saved);
  check(save.ok, "save ok");
  check(save.count == 4, "save copied four outputs");
  std::size_t copied = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    if (fs::is_regular_file(saved / (std::to_string(i + 1) + ".out")))
      ++copied;
  }
  check(copied == 4, "copied files exist");

  // A second save after the first still sees all originals => save copied.
  SaveInfo save_again = kernel.save_to(root / "saved_copy_again");
  check(save_again.ok && save_again.count == 4,
        "originals remain after copy save");

  // Stop: progress must not be rewritten to full; completed cases stay, the
  // rest remain Pending (matching the kernel's original behavior).
  check(kernel.start({}, error), "start for stop");
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  kernel.stop();
  while (kernel.running())
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const Snapshot stopped = kernel.snapshot();
  check(stopped.cancelled, "stop marks cancelled");
  check(!stopped.running, "stop finishes the run");
  check(stopped.run_wall.count() > 0, "stopped run has wall");

  // Missing cases (source is still valid).
  options.cases_dir = root / "missing_tests";
  kernel.apply(options, error);
  RefreshResult missing_cases = kernel.refresh();
  check(!missing_cases.ok && missing_cases.error == ErrorKind::CasesNotFound,
        "missing cases reported");
  check(!kernel.scanned(), "missing cases clears scanned");

  // Restore cases and run refresh once more.
  options.cases_dir = root / "tests";
  kernel.apply(options, error);
  kernel.refresh();

  // A subset run leaves the unchosen cases Skipped; they still count as done,
  // exactly as the snapshot's old full scan of results did.
  check(kernel.start({0, 2}, error), "start subset");
  while (kernel.running())
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  {
    const Snapshot subset = kernel.snapshot();
    check(subset.done == 4, "subset done includes skipped");
    check(subset.unchecked == 0, "subset skipped not unchecked");
  }

  // CE.
  write_file(source_path, "int main() { this is not C++; }\n");
  kernel.apply(options, error);
  RefreshResult ce = kernel.refresh();
  check(!ce.ok && ce.error == ErrorKind::CompileFailed, "CE reported");
  check(ce.compiled && !ce.compile.ok, "CE compile info");
  check(!kernel.compiled(), "CE clears compiled");
  check(!kernel.start({}, error), "start after CE rejected");

  // Missing source.
  options.source = root / "missing.cpp";
  kernel.apply(options, error);
  RefreshResult missing_source = kernel.refresh();
  check(!missing_source.ok && missing_source.error == ErrorKind::SourceNotFound,
        "missing source reported");

  fs::remove_all(root, ec);
  if (failures != 0) {
    std::printf("[FAIL] %d checks failed\n", failures);
    return 1;
  }
  std::printf("[ ok ] all kernel checks passed\n");
  return 0;
}

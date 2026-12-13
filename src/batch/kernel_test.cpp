// self-check for development:
// not for users, verify the compilation/scan/run/download/save of the kernel.
#include "batch/kernel.hpp"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {

void write_file(const std::filesystem::path &path, const std::string &text) {
  std::ofstream out(path, std::ios::binary);
  out << text;
}

} // namespace

int main() {
  namespace fs = std::filesystem;
  using namespace coding::batch;

  const fs::path root = fs::current_path() / ".coding" / "cg_bkernel_test";
  std::error_code ec;
  fs::remove_all(root, ec);
  fs::create_directories(root / "src", ec);
  fs::create_directories(root / "tests", ec);

  write_file(root / "src" / "a.cpp",
             "#include <cstdio>\n"
             "int main() {\n"
             "  long long n = 0;\n"
             "  if (std::scanf(\"%lld\", &n) != 1) return 1;\n"
             "  if (n < 0) return 2;\n"
             "  volatile long long x = 0;\n"
             "  for (long long i = 0; i < n; ++i) x += i;\n"
             "  std::printf(\"%lld\\n\", x);\n"
             "  return 0;\n"
             "}\n");
  write_file(root / "tests" / "1.in", "5\n");
  write_file(root / "tests" / "1.ans", "11\n");             // WA
  write_file(root / "tests" / "2.in", "100000000000000\n"); // TLE
  write_file(root / "tests" / "3.in", "-1\n");              // RE
  write_file(root / "tests" / "4.in", "5\n");               // Unchecked

  const fs::path tmp = root / "tmp";
  fs::create_directories(tmp, ec);
  _putenv_s("TMP", tmp.string().c_str());
  _putenv_s("TEMP", tmp.string().c_str());

  Options options;
  options.base = root;
  options.config_path = root / "config.toml";
  options.coding_dir = root / ".coding";
  options.build_dir = options.coding_dir / "build";
  options.cache_path = options.coding_dir / "cache";
  options.work_dir = options.coding_dir / "work";
  options.source = root / "src" / "a.cpp";
  options.cases_dir = root / "tests";
  options.output_dir = root / "saved";
  options.args = {"g++", "-std=c++17"};
  options.time_limit = std::chrono::milliseconds(300);
  options.memory_limit = 256 * 1024 * 1024;
  options.threads = 4;

  Kernel kernel;
  std::string error;
  if (!kernel.apply(options, error)) {
    std::printf("[test] apply: %s\n", error.c_str());
    return 1;
  }
  if (!kernel.compile(error)) {
    std::printf("[test] compile: %s\n", error.c_str());
    return 1;
  }
  if (!kernel.scan(error)) {
    std::printf("[test] scan: %s\n", error.c_str());
    return 1;
  }
  std::printf("[test] up_to_date=%d exe=%llu cases=%zu\n",
              kernel.up_to_date() ? 1 : 0,
              static_cast<unsigned long long>(kernel.exe_size()),
              kernel.cases().size());
  if (!kernel.start({}, error)) {
    std::printf("[test] start: %s\n", error.c_str());
    return 1;
  }
  while (kernel.running())
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

  const Snapshot snap = kernel.snapshot();
  std::printf("[test] done=%zu accepted=%zu unchecked=%zu max_cpu=%lldms\n",
              snap.done, snap.accepted, snap.unchecked,
              static_cast<long long>(snap.max_cpu.count()));
  for (std::size_t i = 0; i < snap.results.size(); ++i)
    std::printf("[test] %zu %s\n", i, verdict_name(snap.results[i].verdict));

  const Diff *diff = kernel.diff_of(0);
  if (diff != nullptr)
    std::printf("[test] diff hunks=%zu changed=%zu\n", diff->hunks.size(),
                diff->changed_lines);
  else
    std::printf("[test] diff none\n");

  fs::path saved;
  if (kernel.save_to(root / "saved", error))
    std::printf("[test] saved ok\n");
  else
    std::printf("[test] save: %s\n", error.c_str());

  kernel.start({}, error);
  const bool rejected = !kernel.apply(options, error);
  std::printf("[test] apply_while_running_rejected=%d\n", rejected ? 1 : 0);
  kernel.stop();
  return 0;
}

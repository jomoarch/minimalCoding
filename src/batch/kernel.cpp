#include "batch/kernel.hpp"

#include "app/builder.hpp"
#include "base/hash.hpp"
#include "io/config.hpp"
#include "io/source.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace coding {
namespace batch {

namespace {

std::string read_file(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::string normalize(const std::string &text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
      continue;
    out.push_back(text[i]);
  }
  std::string trimmed;
  std::size_t begin = 0;
  while (begin <= out.size()) {
    const std::size_t nl = out.find('\n', begin);
    const std::size_t end = nl == std::string::npos ? out.size() : nl;
    std::size_t e = end;
    while (e > begin && (out[e - 1] == ' ' || out[e - 1] == '\t'))
      --e;
    trimmed.append(out, begin, e - begin);
    if (nl == std::string::npos)
      break;
    trimmed.push_back('\n');
    begin = nl + 1;
  }
  while (!trimmed.empty() && trimmed.back() == '\n')
    trimmed.pop_back();
  return trimmed;
}

bool same_output(const std::string &actual, const std::string &expected) {
  return normalize(actual) == normalize(expected);
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

struct NameKey {
  std::string class_key;
  std::vector<std::string> digits;
};

NameKey make_name_key(const std::string &stem) {
  NameKey key;
  for (std::size_t i = 0; i < stem.size();) {
    if (is_digit(stem[i])) {
      std::size_t j = i;
      while (j < stem.size() && is_digit(stem[j]))
        ++j;
      std::size_t p = i;
      while (p + 1 < j && stem[p] == '0')
        ++p;
      key.digits.push_back(stem.substr(p, j - p));
      key.class_key += '\x01';
      i = j;
    } else {
      std::size_t j = i;
      while (j < stem.size() && !is_digit(stem[j]))
        ++j;
      key.class_key.append(stem, i, j - i);
      i = j;
    }
  }
  return key;
}

bool compare_name_key(const NameKey &a, const NameKey &b) {
  if (a.class_key != b.class_key)
    return a.class_key < b.class_key;
  for (std::size_t i = 0; i < a.digits.size() && i < b.digits.size(); ++i) {
    if (a.digits[i].size() != b.digits[i].size())
      return a.digits[i].size() < b.digits[i].size();
    if (a.digits[i] != b.digits[i])
      return a.digits[i] < b.digits[i];
  }
  return false;
}

bool list_cases(const std::filesystem::path &dir, std::vector<Case> &cases,
                std::string &error) {
  cases.clear();
  std::error_code ec;
  if (!std::filesystem::is_directory(dir, ec)) {
    error = "case directory not found: " + dir.string();
    return false;
  }
  struct Item {
    std::string name;
    std::filesystem::path input;
    NameKey key;
  };
  std::vector<Item> items;
  for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec) {
      error = "cannot list " + dir.string() + ": " + ec.message();
      return false;
    }
    if (!entry.is_regular_file(ec) || entry.path().extension() != ".in")
      continue;
    const std::string name = entry.path().stem().string();
    items.push_back({name, entry.path(), make_name_key(name)});
  }
  std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
    return compare_name_key(a.key, b.key);
  });
  cases.reserve(items.size());
  for (const Item &item : items) {
    Case c;
    c.name = item.name;
    c.input = item.input;
    const std::filesystem::path as_ans = dir / (item.name + ".ans");
    const std::filesystem::path as_out = dir / (item.name + ".out");
    if (std::filesystem::is_regular_file(as_ans, ec)) {
      c.expected = as_ans;
      c.has_expected = true;
    } else if (std::filesystem::is_regular_file(as_out, ec)) {
      c.expected = as_out;
      c.has_expected = true;
    }
    cases.push_back(std::move(c));
  }
  return true;
}

AppConfig to_config(const Options &options) {
  AppConfig cfg;
  cfg.base = options.base;
  cfg.config_path = options.config_path;
  cfg.source_path = options.source;
  cfg.coding_dir = options.coding_dir;
  cfg.build_dir = options.build_dir;
  cfg.cache_path = options.cache_path;
  cfg.work_dir = options.work_dir;
  cfg.args = options.args;
  cfg.inject_header = options.inject_header;
  cfg.inject_probe = false;
  cfg.time_limit = options.time_limit;
  cfg.memory_limit_bytes = options.memory_limit;
  cfg.batch_thread_max = options.threads;
  cfg.batch_output = options.output_dir;
  return cfg;
}

Verdict to_verdict(const RunnerResult &result, bool has_expected, bool accepted,
                   bool killed) {
  if (killed)
    return Verdict::Killed;
  switch (result.status) {
  case RunnerStatus::TimeLimitExceeded:
    return Verdict::TimeLimitExceeded;
  case RunnerStatus::MemoryLimitExceeded:
    return Verdict::MemoryLimitExceeded;
  case RunnerStatus::RuntimeError:
    return Verdict::RuntimeError;
  case RunnerStatus::SystemError:
    return Verdict::SystemError;
  case RunnerStatus::Success:
    if (!has_expected)
      return Verdict::Unchecked;
    return accepted ? Verdict::Accepted : Verdict::WrongAnswer;
  }
  return Verdict::SystemError;
}

// A source fingerprint must cover everything that can change the executable:
// resolved source path + source bytes + compiler args + probe header.
bool fingerprint_source(const std::filesystem::path &source,
                        const Options &options, std::string &out,
                        std::string &error) {
  std::string source_digest;
  if (!hash::file_sha256(source, source_digest)) {
    error = "cannot hash source: " + source.string();
    return false;
  }

  hash::Sha256 digest;
  if (!digest.ok()) {
    error = "cannot create the source fingerprint";
    return false;
  }

  digest.write("source");
  digest.write(source.u8string());
  digest.write(source_digest);

  for (const std::string &arg : options.args) {
    digest.write("arg");
    digest.write(arg);
  }

  digest.write("inject");
  digest.write(options.inject_header.u8string());
  if (!options.inject_header.empty()) {
    std::string header_digest;
    std::error_code ec;
    if (std::filesystem::is_regular_file(options.inject_header, ec)) {
      if (!hash::file_sha256(options.inject_header, header_digest)) {
        error = "cannot hash probe header: " + options.inject_header.string();
        return false;
      }
      digest.write(header_digest);
    } else {
      digest.write("missing");
    }
  }

  out = digest.hex();
  if (out.empty()) {
    error = "cannot create the source fingerprint";
    return false;
  }
  return true;
}

// A cases fingerprint covers every input and every expected output, so a
// same-name/same-size/same-mtime edit is still detected.
bool fingerprint_cases(const std::vector<Case> &cases, std::string &out,
                       std::string &error) {
  hash::Sha256 digest;
  if (!digest.ok()) {
    error = "cannot create the cases fingerprint";
    return false;
  }

  digest.write("cases");
  digest.write_u64(cases.size());

  for (const Case &c : cases) {
    digest.write("name");
    digest.write(c.name);
    digest.write("input");
    digest.write(c.input.u8string());

    std::string input_digest;
    if (!hash::file_sha256(c.input, input_digest)) {
      error = "cannot hash case input: " + c.input.string();
      return false;
    }
    digest.write(input_digest);

    digest.write(c.has_expected ? "expected" : "unchecked");
    if (c.has_expected) {
      digest.write(c.expected.u8string());
      std::string expected_digest;
      if (!hash::file_sha256(c.expected, expected_digest)) {
        error = "cannot hash case answer: " + c.expected.string();
        return false;
      }
      digest.write(expected_digest);
    }
  }

  out = digest.hex();
  if (out.empty()) {
    error = "cannot create the cases fingerprint";
    return false;
  }
  return true;
}

ScanInfo scan_info_of(const std::vector<Case> &cases) {
  ScanInfo info;
  info.ok = true;
  info.cases = cases.size();
  for (const Case &c : cases) {
    if (c.has_expected)
      ++info.with_expected;
    else
      ++info.without_expected;
  }
  return info;
}

} // namespace

const char *verdict_name(Verdict verdict) {
  switch (verdict) {
  case Verdict::Accepted:
    return "AC";
  case Verdict::WrongAnswer:
    return "WA";
  case Verdict::Unchecked:
    return "NA";
  case Verdict::TimeLimitExceeded:
    return "TLE";
  case Verdict::MemoryLimitExceeded:
    return "MLE";
  case Verdict::RuntimeError:
    return "RE";
  case Verdict::Killed:
    return "KE";
  case Verdict::Skipped:
    return "SK";
  case Verdict::SystemError:
    return "SE";
  case Verdict::Running:
    return "run";
  case Verdict::Pending:
    break;
  }
  return "pending";
}

bool verdict_finished(Verdict verdict) {
  return verdict != Verdict::Pending && verdict != Verdict::Running;
}

Kernel::Kernel() = default;

Kernel::~Kernel() {
  stop();
  join_workers();
}

void Kernel::set_event_callback(std::function<void(Event)> callback) {
  std::lock_guard<std::mutex> lock(m_);
  callback_ = std::move(callback);
}

void Kernel::emit(Event event) {
  std::function<void(Event)> callback;
  {
    std::lock_guard<std::mutex> lock(m_);
    callback = callback_;
  }
  if (callback)
    callback(event);
}

void Kernel::bump_locked() { ++revision_; }

void Kernel::reset_result_stats_locked() {
  done_ = 0;
  accepted_ = 0;
  unchecked_ = 0;
  max_cpu_ = std::chrono::milliseconds(0);
  max_memory_ = 0;
}

void Kernel::add_result_stats_locked(const CaseResult &result) {
  if (!verdict_finished(result.verdict))
    return;
  ++done_;
  if (result.verdict == Verdict::Accepted)
    ++accepted_;
  if (result.verdict == Verdict::Unchecked)
    ++unchecked_;
  max_cpu_ = std::max(max_cpu_, result.cpu);
  max_memory_ = std::max(max_memory_, result.memory);
}

void Kernel::remove_result_stats_locked(const CaseResult &result) {
  if (!verdict_finished(result.verdict))
    return;
  --done_;
  if (result.verdict == Verdict::Accepted)
    --accepted_;
  if (result.verdict == Verdict::Unchecked)
    --unchecked_;

  // Maxima cannot be decremented cheaply. Only recompute when the removed
  // result could have been a maximum; this is rare (duplicate worker order).
  if (result.cpu >= max_cpu_ || result.memory >= max_memory_) {
    max_cpu_ = std::chrono::milliseconds(0);
    max_memory_ = 0;
    for (const CaseResult &other : results_) {
      if (!verdict_finished(other.verdict))
        continue;
      max_cpu_ = std::max(max_cpu_, other.cpu);
      max_memory_ = std::max(max_memory_, other.memory);
    }
  }
}

void Kernel::recompute_result_stats_locked() {
  reset_result_stats_locked();
  for (const CaseResult &result : results_)
    add_result_stats_locked(result);
}

void Kernel::clear_results_locked() {
  results_.assign(cases_.size(), CaseResult{});
  reset_result_stats_locked();
  diff_case_ = -1;
}

void Kernel::clear_scan_locked() {
  scanned_ = false;
  scan_info_ = ScanInfo{};
  cases_.clear();
  results_.clear();
  reset_result_stats_locked();
  diff_case_ = -1;
  run_wall_ = std::chrono::milliseconds(0);
  cancelled_ = false;
}

bool Kernel::apply(const Options &options, std::string &error) {
  std::lock_guard<std::mutex> lock(m_);
  if (running_ || phase_ != Phase::Idle) {
    error = "cannot change options while busy";
    return false;
  }
  if (options.time_limit.count() <= 0) {
    error = "time limit must be positive";
    return false;
  }
  if (options.memory_limit == 0) {
    error = "memory limit must be positive";
    return false;
  }

  Options next = options;
  if (next.threads == 0)
    next.threads = 1;
  next.threads = std::min<std::size_t>(next.threads, 64);

  pending_runtime_changed_ = next.time_limit != options_.time_limit ||
                             next.memory_limit != options_.memory_limit ||
                             next.threads != options_.threads;

  options_ = std::move(next);
  dirty_ = true;
  bump_locked();
  return true;
}

Options Kernel::options() const {
  std::lock_guard<std::mutex> lock(m_);
  return options_;
}

RefreshResult Kernel::refresh() {
  RefreshResult result;
  Options options;
  bool runtime_changed = false;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (running_ || phase_ != Phase::Idle) {
      result.error = ErrorKind::Busy;
      result.message = running_ ? "cannot refresh while running"
                                : "another operation is in progress";
      return result;
    }
    options = options_;
    runtime_changed = pending_runtime_changed_;
    pending_runtime_changed_ = false;
    dirty_ = false;
    phase_ = Phase::Checking;
    bump_locked();
  }
  result.runtime_changed = runtime_changed;

  const std::filesystem::path target =
      options.source.empty() ? options.base / "src" : options.source;
  SourceResult picked = pick_source(target);
  if (!picked) {
    result.source_changed = true;
    result.error = ErrorKind::SourceNotFound;
    result.message = picked.message;
    result.compile.ok = false;
    result.compile.message = picked.message;
    result.compile.source = target;
    {
      std::lock_guard<std::mutex> lock(m_);
      resolved_source_.clear();
      compile_info_ = result.compile;
      compile_message_ = picked.message;
      compiled_ = false;
      clear_scan_locked();
      phase_ = Phase::Idle;
      bump_locked();
    }
    return result;
  }

  const std::filesystem::path resolved = picked.source.path;
  {
    std::lock_guard<std::mutex> lock(m_);
    resolved_source_ = resolved;
    bump_locked();
  }

  std::string source_fp;
  std::string fingerprint_error;
  if (!fingerprint_source(resolved, options, source_fp, fingerprint_error)) {
    result.source_changed = true;
    result.error = ErrorKind::CompileFailed;
    result.message = fingerprint_error;
    result.compile.ok = false;
    result.compile.message = fingerprint_error;
    result.compile.source = resolved;
    {
      std::lock_guard<std::mutex> lock(m_);
      compile_info_ = result.compile;
      compile_message_ = fingerprint_error;
      compiled_ = false;
      clear_scan_locked();
      phase_ = Phase::Idle;
      bump_locked();
    }
    return result;
  }

  bool source_changed = false;
  {
    std::lock_guard<std::mutex> lock(m_);
    std::error_code ec;
    const bool exe_exists = std::filesystem::is_regular_file(exe_, ec);
    source_changed = !have_source_fingerprint_ ||
                     source_fp != source_fingerprint_ || !compiled_ ||
                     !exe_exists;
  }
  result.source_changed = source_changed;

  if (source_changed) {
    {
      std::lock_guard<std::mutex> lock(m_);
      phase_ = Phase::Compiling;
      bump_locked();
    }
    emit(Event::CompileStarted);

    CompileInfo info;
    info.source = resolved;
    std::string compile_error;
    BuildPaths paths;
    try {
      paths = build_paths(to_config(options), resolved);
    } catch (const std::exception &ex) {
      info.message = ex.what();
    }

    if (!paths.source.empty()) {
      BuildOption opt;
      opt.source_path = paths.source;
      opt.output_path = paths.exe;
      opt.args = options.args;
      opt.base = options.base;
      opt.cache_path = options.cache_path;
      opt.cache_key = recipe_cache_key(paths.key, false, options.args,
                                       options.inject_header);
      opt.trash_dir = options.build_dir / ".trash";
      opt.pch_dir = options.coding_dir / "pch";
      opt.extra_deps.push_back(options.config_path);
      opt.force_rebuild = false;

      const BuildResult build = ensure_built(opt);
      info.ok = build.success;
      info.rebuilt = build.rebuilt;
      info.time = build.compile_time;
      info.reason = build.reason;
      info.message = build.message;
      if (build.success) {
        std::error_code ec;
        info.exe_size = std::filesystem::file_size(paths.exe, ec);
        if (ec)
          info.exe_size = 0;
        info.message.clear();
        {
          std::lock_guard<std::mutex> lock(m_);
          compiled_ = true;
          exe_ = paths.exe;
          source_ = paths.source;
          resolved_source_ = resolved;
          source_fingerprint_ = source_fp;
          have_source_fingerprint_ = true;
          compile_info_ = info;
          compile_message_.clear();
          run_wall_ = std::chrono::milliseconds(0);
          cancelled_ = false;
          clear_results_locked();
          ++epoch_;
          phase_ = Phase::Checking;
          bump_locked();
        }
      } else {
        if (info.message.empty())
          info.message = "compile failed";
        compile_error = info.message;
        {
          std::lock_guard<std::mutex> lock(m_);
          compiled_ = false;
          compile_info_ = info;
          compile_message_ = compile_error;
          clear_scan_locked();
          phase_ = Phase::Idle;
          bump_locked();
        }
      }
    } else {
      if (info.message.empty())
        info.message = "cannot prepare the build";
      compile_error = info.message;
      std::lock_guard<std::mutex> lock(m_);
      compiled_ = false;
      compile_info_ = info;
      compile_message_ = compile_error;
      clear_scan_locked();
      phase_ = Phase::Idle;
      bump_locked();
    }

    emit(Event::Compiled);
    result.compiled = true;
    result.compile = info;

    if (!info.ok) {
      result.error = ErrorKind::CompileFailed;
      result.message = info.message;
      return result;
    }
  } else {
    std::lock_guard<std::mutex> lock(m_);
    result.compile = compile_info_;
  }

  std::vector<Case> cases;
  std::string cases_error;
  if (!list_cases(options.cases_dir, cases, cases_error)) {
    ScanInfo info;
    info.ok = false;
    info.message = cases_error;
    std::error_code ignored;
    const bool dir_exists =
        std::filesystem::is_directory(options.cases_dir, ignored);
    result.cases_changed = true;
    result.scanned = false;
    result.scan = info;
    result.error =
        dir_exists ? ErrorKind::ScanFailed : ErrorKind::CasesNotFound;
    result.message = cases_error;
    {
      std::lock_guard<std::mutex> lock(m_);
      clear_scan_locked();
      scan_info_ = info;
      phase_ = Phase::Idle;
      bump_locked();
    }
    return result;
  }

  std::string cases_fp;
  if (!fingerprint_cases(cases, cases_fp, fingerprint_error)) {
    ScanInfo info;
    info.ok = false;
    info.message = fingerprint_error;
    result.cases_changed = true;
    result.scanned = false;
    result.scan = info;
    result.error = ErrorKind::ScanFailed;
    result.message = fingerprint_error;
    {
      std::lock_guard<std::mutex> lock(m_);
      clear_scan_locked();
      scan_info_ = info;
      phase_ = Phase::Idle;
      bump_locked();
    }
    return result;
  }

  bool cases_changed = false;
  {
    std::lock_guard<std::mutex> lock(m_);
    cases_changed =
        !have_cases_fingerprint_ || cases_fp != cases_fingerprint_ || !scanned_;
  }
  result.cases_changed = cases_changed;

  if (cases_changed) {
    {
      std::lock_guard<std::mutex> lock(m_);
      phase_ = Phase::Scanning;
      bump_locked();
    }
    emit(Event::ScanStarted);

    ScanInfo info = scan_info_of(cases);
    {
      std::lock_guard<std::mutex> lock(m_);
      cases_ = std::move(cases);
      results_.assign(cases_.size(), CaseResult{});
      reset_result_stats_locked();
      scan_info_ = info;
      cases_fingerprint_ = cases_fp;
      have_cases_fingerprint_ = true;
      scanned_ = true;
      run_wall_ = std::chrono::milliseconds(0);
      cancelled_ = false;
      diff_case_ = -1;
      ++epoch_;
      phase_ = Phase::Idle;
      bump_locked();
    }
    emit(Event::Scanned);
    result.scanned = true;
    result.scan = info;
  } else {
    std::lock_guard<std::mutex> lock(m_);
    result.scan = scan_info_;
    phase_ = Phase::Idle;
    bump_locked();
  }

  result.ok = true;
  result.error = ErrorKind::None;
  return result;
}

bool Kernel::compiled() const {
  std::lock_guard<std::mutex> lock(m_);
  return compiled_;
}

bool Kernel::scanned() const {
  std::lock_guard<std::mutex> lock(m_);
  return scanned_;
}

Phase Kernel::phase() const {
  std::lock_guard<std::mutex> lock(m_);
  return phase_;
}

std::uint64_t Kernel::revision() const {
  std::lock_guard<std::mutex> lock(m_);
  return revision_;
}

bool Kernel::running() const {
  std::lock_guard<std::mutex> lock(m_);
  return running_;
}

std::filesystem::path Kernel::exe() const {
  std::lock_guard<std::mutex> lock(m_);
  return exe_;
}

std::uintmax_t Kernel::exe_size() const {
  std::lock_guard<std::mutex> lock(m_);
  std::error_code ec;
  return std::filesystem::file_size(exe_, ec);
}

std::filesystem::path Kernel::resolved_source() const {
  std::lock_guard<std::mutex> lock(m_);
  return resolved_source_;
}

std::vector<Case> Kernel::cases() const {
  std::lock_guard<std::mutex> lock(m_);
  return cases_;
}

void Kernel::register_job(std::size_t index, HANDLE job) {
  HANDLE duplicate = nullptr;
  if (!::DuplicateHandle(::GetCurrentProcess(), job, ::GetCurrentProcess(),
                         &duplicate, JOB_OBJECT_TERMINATE, FALSE, 0))
    return;
  std::lock_guard<std::mutex> lock(m_);
  jobs_[index] = duplicate;
}

void Kernel::unregister_job(std::size_t index) {
  HANDLE handle = nullptr;
  {
    std::lock_guard<std::mutex> lock(m_);
    auto it = jobs_.find(index);
    if (it == jobs_.end())
      return;
    handle = it->second;
    jobs_.erase(it);
  }
  ::CloseHandle(handle);
}

std::filesystem::path Kernel::out_path(std::size_t index) const {
  return out_dir_ / (std::to_string(index) + ".out");
}

void Kernel::worker() {
  struct Finally {
    Kernel *kernel;
    ~Finally() {
      if (--kernel->alive_ == 0) {
        {
          std::lock_guard<std::mutex> lock(kernel->m_);
          kernel->running_ = false;
          kernel->phase_ = Phase::Idle;
          kernel->run_wall_ =
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  std::chrono::steady_clock::now() - kernel->run_started_);
          kernel->bump_locked();
        }
        kernel->emit(Event::RunFinished);
      }
    }
  } guard{this};

  for (;;) {
    std::size_t index = 0;
    Options options;
    Case current;
    {
      std::lock_guard<std::mutex> lock(m_);
      if (stopping_ || next_ >= order_.size())
        return;
      index = static_cast<std::size_t>(order_[next_++]);
      if (index >= cases_.size())
        return;
      current = cases_[index];
      options = options_;
      const CaseResult previous = results_[index];
      results_[index].verdict = Verdict::Running;
      remove_result_stats_locked(previous);
      bump_locked();
    }
    emit(Event::CaseStarted);

    SingleRunOption opt;
    opt.exe_path = exe_;
    opt.work_dir = out_dir_;
    opt.time_limit_ms = options.time_limit;
    opt.wall_limit_ms = std::chrono::milliseconds(0); // not wall timeout
    opt.memory_limit_bytes = options.memory_limit;
    opt.input_text = read_file(current.input);
    opt.echo = false;
    opt.colorize_output = false;
    opt.tagged_stream = false;
    opt.merge_stderr = false; // not stderr
    opt.output_file = out_path(index);
    opt.on_started = [this, index](void *, void *job) {
      register_job(index, static_cast<HANDLE>(job));
    };

    SingleRunResult result = run_single(opt);
    unregister_job(index);

    const bool killed = stopping_.load();
    bool accepted = false;
    if (!killed && current.has_expected &&
        result.result.status == RunnerStatus::Success)
      accepted =
          same_output(read_file(opt.output_file), read_file(current.expected));

    CaseResult record;
    record.verdict =
        to_verdict(result.result, current.has_expected, accepted, killed);
    record.cpu = result.result.cpu_time;
    record.memory = result.result.memory_bytes;
    record.note = result.result.message;
    std::error_code ec;
    record.output_bytes = std::filesystem::file_size(opt.output_file, ec);
    if (ec)
      record.output_bytes = 0;

    {
      std::lock_guard<std::mutex> lock(m_);
      if (index < results_.size()) {
        const CaseResult previous = results_[index];
        results_[index] = std::move(record);
        remove_result_stats_locked(previous);
        add_result_stats_locked(results_[index]);
      }
      bump_locked();
    }
    emit(Event::CaseFinished);
  }
}

void Kernel::join_workers() {
  for (std::thread &worker_thread : workers_) {
    if (worker_thread.joinable())
      worker_thread.join();
  }
  workers_.clear();
}

bool Kernel::start(const std::vector<int> &order, std::string &error) {
  join_workers();
  {
    std::lock_guard<std::mutex> lock(m_);
    if (running_ || phase_ != Phase::Idle) {
      error = "already running or busy";
      return false;
    }
    if (dirty_) {
      error = "refresh first";
      return false;
    }
    if (!compiled_) {
      error = "compile first";
      return false;
    }
    if (!scanned_) {
      error = "scan first";
      return false;
    }
    if (cases_.empty()) {
      error = "no cases";
      return false;
    }

    std::vector<int> chosen;
    if (order.empty()) {
      for (std::size_t i = 0; i < cases_.size(); ++i)
        chosen.push_back(static_cast<int>(i));
    } else {
      chosen = order;
    }
    if (chosen.empty()) {
      error = "nothing to run";
      return false;
    }

    results_.assign(cases_.size(), CaseResult{});
    for (const int index : chosen) {
      if (index >= 0 && static_cast<std::size_t>(index) < results_.size())
        results_[static_cast<std::size_t>(index)].verdict = Verdict::Pending;
    }
    for (std::size_t i = 0; i < results_.size(); ++i) {
      if (std::find(chosen.begin(), chosen.end(), static_cast<int>(i)) ==
          chosen.end())
        results_[i].verdict = Verdict::Skipped;
    }
    recompute_result_stats_locked();

    ++epoch_;
    diff_case_ = -1;
    out_dir_ = (options_.coding_dir.empty() ? options_.base / ".coding"
                                            : options_.coding_dir) /
               "batch" / "last";
    std::error_code ec;
    std::filesystem::remove_all(out_dir_, ec);
    std::filesystem::create_directories(out_dir_, ec);

    order_ = std::move(chosen);
    next_ = 0;
    stopping_ = false;
    running_ = true;
    cancelled_ = false;
    phase_ = Phase::Running;
    run_started_ = std::chrono::steady_clock::now();
    run_wall_ = std::chrono::milliseconds(0);
    const std::size_t count =
        std::min<std::size_t>(options_.threads, order_.size());
    alive_ = static_cast<int>(count);
    workers_.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
      workers_.emplace_back([this] { worker(); });
    bump_locked();
  }
  emit(Event::RunStarted);
  return true;
}

void Kernel::stop() {
  std::vector<HANDLE> handles;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (!running_)
      return;
    stopping_ = true;
    next_ = order_.size();
    cancelled_ = true;
    for (auto &item : jobs_)
      handles.push_back(item.second);
    jobs_.clear();
    bump_locked();
  }
  for (HANDLE handle : handles) {
    ::TerminateJobObject(handle, 1);
    ::CloseHandle(handle);
  }
  emit(Event::Stopped);
}

Snapshot Kernel::snapshot() const {
  Snapshot out;
  std::lock_guard<std::mutex> lock(m_);
  out.results = results_;
  out.total = results_.size();
  out.done = done_;
  out.accepted = accepted_;
  out.unchecked = unchecked_;
  out.max_cpu = max_cpu_;
  out.max_memory = max_memory_;
  out.running = running_;
  out.compiled = compiled_;
  out.scanned = scanned_;
  out.dirty = dirty_;
  out.phase = phase_;
  out.revision = revision_;
  out.run_wall = run_wall_;
  out.cancelled = cancelled_;
  out.compile = compile_info_;
  out.scan = scan_info_;
  out.saved = save_info_;
  out.resolved_source = resolved_source_;
  out.compile_message = compile_message_;
  out.exe_size = compile_info_.exe_size;
  return out;
}

std::string Kernel::read_output(std::size_t index) const {
  std::filesystem::path path;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (index >= cases_.size())
      return {};
    path = out_path(index);
  }
  return read_file(path);
}

std::string Kernel::read_expected(std::size_t index) const {
  std::filesystem::path path;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (index >= cases_.size() || !cases_[index].has_expected)
      return {};
    path = cases_[index].expected;
  }
  return read_file(path);
}

const Diff *Kernel::diff_of(std::size_t index) {
  std::uint64_t epoch = 0;
  std::filesystem::path expected;
  bool has_expected = false;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (index >= cases_.size() || results_.size() != cases_.size())
      return nullptr;
    if (diff_case_ == static_cast<int>(index) && diff_epoch_ == epoch_)
      return &diff_cache_;
    if (verdict_finished(results_[index].verdict) &&
        results_[index].verdict == Verdict::Accepted)
      return nullptr;
    epoch = epoch_;
    has_expected = cases_[index].has_expected;
    expected = cases_[index].expected;
  }
  if (!has_expected)
    return nullptr;

  Diff diff = compute_diff(read_file(expected), read_file(out_path(index)));
  {
    std::lock_guard<std::mutex> lock(m_);
    if (epoch_ == epoch) {
      diff_case_ = static_cast<int>(index);
      diff_epoch_ = epoch;
      diff_cache_ = std::move(diff);
    }
  }
  return &diff_cache_;
}

SaveInfo Kernel::save_to(const std::filesystem::path &dir) {
  SaveInfo info;
  info.dir = dir;
  bool saved = false;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (running_ || phase_ != Phase::Idle) {
      info.message = "cannot save while running";
      return info;
    }
    if (dirty_) {
      info.message = "refresh first";
      return info;
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
      info.message = "cannot create " + dir.string() + ": " + ec.message();
      save_info_ = info;
      bump_locked();
      return info;
    }
    for (std::size_t i = 0; i < cases_.size(); ++i) {
      const std::filesystem::path from = out_path(i);
      if (!std::filesystem::is_regular_file(from, ec))
        continue;
      const std::filesystem::path to = dir / (cases_[i].name + ".out");
      std::filesystem::copy_file(
          from, to, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        info.message = "cannot save " + to.string() + ": " + ec.message();
        save_info_ = info;
        bump_locked();
        return info;
      }
      ++info.count;
    }
    info.ok = true;
    save_info_ = info;
    bump_locked();
    saved = true;
  }
  if (saved)
    emit(Event::Saved);
  return info;
}

} // namespace batch
} // namespace coding

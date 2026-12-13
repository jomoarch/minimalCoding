#include "batch/kernel.hpp"

#include "app/builder.hpp"
#include "io/config.hpp"
#include "io/source.hpp"

#include <algorithm>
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

bool Kernel::apply(const Options &options, std::string &error) {
  std::lock_guard<std::mutex> lock(m_);
  if (running_) {
    error = "cannot change options while running";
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
  options_ = options;
  if (options_.threads == 0)
    options_.threads = 1;
  options_.threads = std::min<std::size_t>(options_.threads, 64);
  return true;
}

Options Kernel::options() const {
  std::lock_guard<std::mutex> lock(m_);
  return options_;
}

bool Kernel::compile(std::string &error) {
  Options options;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (running_) {
      error = "cannot compile while running";
      return false;
    }
    options = options_;
  }

  const std::filesystem::path target =
      options.source.empty() ? options.base / "src" : options.source;
  const SourceResult picked = pick_source(target);
  if (!picked) {
    {
      std::lock_guard<std::mutex> lock(m_);
      compile_message_ = picked.message;
      compiled_ = false;
    }
    error = picked.message;
    emit(Event::Compiled);
    return false;
  }

  BuildPaths paths;
  try {
    paths = build_paths(to_config(options), picked.source.path);
  } catch (const std::exception &ex) {
    error = ex.what();
    return false;
  }

  BuildOption opt;
  opt.source_path = paths.source;
  opt.output_path = paths.exe;
  opt.args = options.args;
  opt.base = options.base;
  opt.cache_path = options.cache_path;
  opt.cache_key =
      recipe_cache_key(paths.key, false, options.args, options.inject_header);
  opt.trash_dir = options.build_dir / ".trash";
  opt.pch_dir = options.coding_dir / "pch";
  opt.extra_deps.push_back(options.config_path);
  opt.force_rebuild = false;

  const BuildResult result = ensure_built(opt);
  if (!result) {
    {
      std::lock_guard<std::mutex> lock(m_);
      compile_message_ =
          result.message.empty() ? "compile failed" : result.message;
      compiled_ = false;
    }
    error = compile_message_;
    emit(Event::Compiled);
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(m_);
    compile_message_.clear();
    compiled_ = true;
    exe_ = paths.exe;
    source_ = paths.source;
    std::error_code ec;
    source_stamp_ = std::filesystem::last_write_time(source_, ec);
    source_size_ = ec ? 0 : std::filesystem::file_size(source_, ec);
  }
  error.clear();
  emit(Event::Compiled);
  return true;
}

bool Kernel::up_to_date() const {
  std::lock_guard<std::mutex> lock(m_);
  if (!compiled_)
    return false;
  std::error_code ec;
  if (!std::filesystem::is_regular_file(exe_, ec))
    return false;
  const auto stamp = std::filesystem::last_write_time(source_, ec);
  if (ec || stamp != source_stamp_)
    return false;
  const auto size = std::filesystem::file_size(source_, ec);
  return !ec && size == source_size_;
}

bool Kernel::compiled() const {
  std::lock_guard<std::mutex> lock(m_);
  return compiled_;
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

bool Kernel::scan(std::string &error) {
  std::filesystem::path dir;
  {
    std::lock_guard<std::mutex> lock(m_);
    if (running_) {
      error = "cannot rescan while running";
      return false;
    }
    dir = options_.cases_dir;
  }
  if (dir.empty()) {
    std::lock_guard<std::mutex> lock(m_);
    cases_.clear();
    results_.clear();
    diff_case_ = -1;
    return true;
  }
  std::vector<Case> cases;
  if (!list_cases(dir, cases, error))
    return false;
  {
    std::lock_guard<std::mutex> lock(m_);
    cases_ = std::move(cases);
    results_.assign(cases_.size(), CaseResult{});
    diff_case_ = -1;
  }
  emit(Event::Scanned);
  return true;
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
      results_[index].verdict = Verdict::Running;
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
      if (index < results_.size())
        results_[index] = std::move(record);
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
  std::lock_guard<std::mutex> lock(m_);
  if (running_) {
    error = "already running";
    return false;
  }
  if (!compiled_) {
    error = "compile first";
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
  const std::size_t count =
      std::min<std::size_t>(options_.threads, order_.size());
  alive_ = static_cast<int>(count);
  workers_.reserve(count);
  for (std::size_t i = 0; i < count; ++i)
    workers_.emplace_back([this] { worker(); });
  return true;
}

void Kernel::stop() {
  std::vector<HANDLE> handles;
  {
    std::lock_guard<std::mutex> lock(m_);
    stopping_ = true;
    next_ = order_.size();
    for (auto &item : jobs_)
      handles.push_back(item.second);
    jobs_.clear();
  }
  for (HANDLE handle : handles) {
    ::TerminateJobObject(handle, 1);
    ::CloseHandle(handle);
  }
}

bool Kernel::running() const {
  std::lock_guard<std::mutex> lock(m_);
  return running_;
}

Snapshot Kernel::snapshot() const {
  Snapshot out;
  std::lock_guard<std::mutex> lock(m_);
  out.results = results_;
  out.total = results_.size();
  for (const CaseResult &result : results_) {
    if (!verdict_finished(result.verdict))
      continue;
    ++out.done;
    if (result.verdict == Verdict::Accepted)
      ++out.accepted;
    if (result.verdict == Verdict::Unchecked)
      ++out.unchecked;
    out.max_cpu = std::max(out.max_cpu, result.cpu);
    out.max_memory = std::max(out.max_memory, result.memory);
  }
  out.running = running_;
  out.compiled = compiled_;
  out.compile_message = compile_message_;
  std::error_code ec;
  out.exe_size = std::filesystem::file_size(exe_, ec);
  return out;
}

std::string Kernel::read_output(std::size_t index) const {
  return read_file(out_path(index));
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

bool Kernel::save_to(const std::filesystem::path &dir, std::string &error) {
  std::lock_guard<std::mutex> lock(m_);
  if (running_) {
    error = "cannot save while running";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    error = "cannot create " + dir.string() + ": " + ec.message();
    return false;
  }
  for (std::size_t i = 0; i < cases_.size(); ++i) {
    const std::filesystem::path from = out_path(i);
    if (!std::filesystem::is_regular_file(from, ec))
      continue;
    const std::filesystem::path to = dir / (cases_[i].name + ".out");
    std::filesystem::rename(from, to, ec);
    if (ec) {
      ec.clear();
      std::filesystem::copy_file(
          from, to, std::filesystem::copy_options::overwrite_existing, ec);
      if (ec) {
        error = "cannot save " + to.string() + ": " + ec.message();
        return false;
      }
      std::filesystem::remove(from, ec);
    }
  }
  return true;
}

} // namespace batch
} // namespace coding

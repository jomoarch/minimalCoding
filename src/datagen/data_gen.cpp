#include "datagen/data_gen.hpp"

#include "base/hash.hpp"
#include "datagen/data_gen_build.hpp"
#include "datagen/run_to_file.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <iomanip>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace coding {
namespace datagen {

const char *status_name(PointStatus status) {
  switch (status) {
  case PointStatus::WaitingInput:
    return "waiting";
  case PointStatus::InputError:
    return "input error";
  case PointStatus::NoAnswer:
    return "no answer";
  case PointStatus::Running:
    return "running";
  case PointStatus::Done:
    return "done";
  case PointStatus::Crashed:
    return "crashed";
  }
  return "?";
}

bool status_terminal(PointStatus status) {
  return status == PointStatus::InputError || status == PointStatus::Done ||
         status == PointStatus::Crashed;
}

namespace {

std::uintmax_t file_size_of(const std::filesystem::path &path) {
  std::error_code ec;
  if (path.empty() || !std::filesystem::exists(path, ec))
    return 0;
  const std::uintmax_t size = std::filesystem::file_size(path, ec);
  return ec ? 0 : size;
}

std::vector<std::string> split_opts(const std::string &opts) {
  std::vector<std::string> out;
  std::string current;
  bool quoted = false;
  for (char c : opts) {
    if (c == '"') {
      quoted = !quoted;
      continue;
    }
    if (!quoted && (c == ' ' || c == '\t')) {
      if (!current.empty()) {
        out.push_back(current);
        current.clear();
      }
      continue;
    }
    current.push_back(c);
  }
  if (!current.empty())
    out.push_back(current);
  return out;
}

std::string session_stamp() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  localtime_s(&tm, &t);
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), "%04d%02d%02d-%02d%02d%02d",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
                tm.tm_min, tm.tm_sec);
  return buffer;
}

std::string numbered(const std::string &prefix, std::size_t index,
                     std::size_t width, const char *suffix) {
  std::ostringstream oss;
  oss << prefix << std::setw(static_cast<int>(width)) << std::setfill('0')
      << index << suffix;
  return oss.str();
}

// if the same disk rename, cross_disked copy+remove
bool move_file(const std::filesystem::path &from,
               const std::filesystem::path &to, std::string &error) {
  std::error_code ec;
  std::filesystem::rename(from, to, ec);
  if (!ec)
    return true;

  ec.clear();
  std::filesystem::copy_file(
      from, to, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec) {
    error = "cannot move " + from.string() + " -> " + to.string() + ": " +
            ec.message();
    return false;
  }
  std::filesystem::remove(from, ec);
  return true;
}

} // namespace

struct Generator::Impl {
  struct Group {
    int id{0};
    std::string name;
    std::string opts;
    std::vector<Point> points;
    bool dead{false};
  };

  struct Task {
    int group{0};
    std::size_t index{0};
    bool answer_only{false};
  };

  mutable std::mutex m;
  Setup setup;
  std::filesystem::path input_src;
  std::filesystem::path answer_src;
  std::filesystem::path input_exe;
  std::filesystem::path answer_exe;
  std::filesystem::path build_root;
  std::filesystem::path cache_path;
  std::filesystem::path temp_root;
  bool built{false};
  bool answers{false};
  std::string last_error;
  std::set<std::pair<int, std::size_t>> in_flight;

  std::vector<std::shared_ptr<Group>> groups;
  int next_id{1};
  std::mt19937_64 rng{std::random_device{}()};

  std::deque<Task> queue;
  std::condition_variable cv;
  std::vector<std::thread> workers;
  bool stopping{false};
  std::map<std::pair<int, std::size_t>, HANDLE> running;
  std::function<void()> progress;

  ~Impl() { shutdown(); }

  std::shared_ptr<Group> find_locked(int id) {
    for (auto &g : groups)
      if (g->id == id)
        return g;
    return nullptr;
  }

  void fire_progress() {
    std::function<void()> callback;
    {
      std::lock_guard<std::mutex> lock(m);
      callback = progress;
    }
    if (callback)
      callback();
  }

  void ensure_workers_locked() {
    if (!workers.empty())
      return;
    const std::size_t count =
        setup.threads == 0 ? 1 : std::min<std::size_t>(setup.threads, 64);
    for (std::size_t i = 0; i < count; ++i)
      workers.emplace_back([this] { worker_main(); });
  }

  void enqueue_locked(int group, std::size_t index, bool answer_only) {
    queue.push_back(Task{group, index, answer_only});
    ensure_workers_locked();
  }

  void notify() { cv.notify_all(); }

  void commit(int group, std::size_t index, PointStatus status,
              std::uintmax_t in_size, std::uintmax_t ans_size, int exit_code,
              std::string note = {}) {
    {
      std::lock_guard<std::mutex> lock(m);
      std::shared_ptr<Group> g = find_locked(group);
      if (!g || g->dead || index >= g->points.size())
        return;
      Point &p = g->points[index];
      p.status = status;
      p.in_size = in_size;
      p.ans_size = ans_size;
      p.exit_code = exit_code;
      p.note = note;
      if (status == PointStatus::InputError || status == PointStatus::Crashed) {
        last_error = "p" + std::to_string(index + 1) +
                     (status == PointStatus::InputError ? " input" : " answer");
        if (!note.empty())
          last_error += ": " + note;
      }
    }
    fire_progress();
  }

  void worker_main();
  void run_task(const Task &task);

  void shutdown() {
    {
      std::lock_guard<std::mutex> lock(m);
      stopping = true;
    }
    cv.notify_all();

    std::vector<HANDLE> handles;
    {
      std::lock_guard<std::mutex> lock(m);
      for (auto &item : running)
        handles.push_back(item.second);
      running.clear();
    }
    for (HANDLE handle : handles) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
    for (std::thread &worker : workers) {
      if (worker.joinable())
        worker.join();
    }
    workers.clear();

    std::error_code ec;
    if (!build_root.empty())
      std::filesystem::remove_all(build_root, ec);
    if (!temp_root.empty())
      std::filesystem::remove_all(temp_root, ec);
    build_root.clear();
    temp_root.clear();
    built = false;
  }
};

void Generator::Impl::worker_main() {
  for (;;) {
    Task task;
    {
      std::unique_lock<std::mutex> lock(m);
      cv.wait(lock, [this] { return stopping || !queue.empty(); });
      if (stopping && queue.empty())
        return;
      task = queue.front();
      queue.pop_front();
    }
    run_task(task);
  }
}

void Generator::Impl::run_task(const Task &task) {
  const std::pair<int, std::size_t> key{task.group, task.index};
  {
    std::lock_guard<std::mutex> lock(m);
    if (!in_flight.insert(key).second)
      return;
  }
  struct InFlightGuard {
    std::mutex &mutex;
    std::set<std::pair<int, std::size_t>> &set;
    std::pair<int, std::size_t> key;
    ~InFlightGuard() {
      std::lock_guard<std::mutex> lock(mutex);
      set.erase(key);
    }
  } in_flight_guard{m, in_flight, key};

  std::string opts;
  std::uint64_t seed = 0;
  std::filesystem::path in;
  std::filesystem::path ans;
  std::filesystem::path in_exe;
  std::filesystem::path ans_exe;
  bool has_answers = false;
  {
    std::lock_guard<std::mutex> lock(m);
    std::shared_ptr<Group> g = find_locked(task.group);
    if (!g || g->dead || task.index >= g->points.size())
      return;
    Point &p = g->points[task.index];
    p.status = PointStatus::Running;
    opts = g->opts;
    seed = p.seed;
    in = p.in;
    ans = p.ans;
    in_exe = input_exe;
    ans_exe = answer_exe;
    has_answers = answers;
  }
  fire_progress();

  const auto register_job = [this, task](HANDLE job) {
    HANDLE duplicate = nullptr;
    if (!::DuplicateHandle(::GetCurrentProcess(), job, ::GetCurrentProcess(),
                           &duplicate, JOB_OBJECT_TERMINATE, FALSE, 0))
      return;
    bool alive = false;
    {
      std::lock_guard<std::mutex> lock(m);
      std::shared_ptr<Group> g = find_locked(task.group);
      alive = g && !g->dead && task.index < g->points.size();
      if (alive)
        running[{task.group, task.index}] = duplicate;
    }
    if (!alive) {
      ::TerminateJobObject(duplicate, 1);
      ::CloseHandle(duplicate);
    }
  };

  const auto release_job = [this, task] {
    HANDLE handle = nullptr;
    {
      std::lock_guard<std::mutex> lock(m);
      auto it = running.find({task.group, task.index});
      if (it != running.end()) {
        handle = it->second;
        running.erase(it);
      }
    }
    if (handle != nullptr)
      ::CloseHandle(handle);
  };

  if (!task.answer_only) {
    RunFileOption run;
    run.exe = in_exe;
    run.args.push_back("--seed");
    run.args.push_back(std::to_string(seed));
    for (std::string &extra : split_opts(opts))
      run.args.push_back(extra);
    run.stdout_path = in;
    run.work_dir = in.parent_path();
    run.on_started = register_job;

    const RunFileResult result = run_to_files(run);
    release_job();

    // Prefer the size measured through the output handle: reading a just
    // written file by path can observe a stale 0 in its directory entry.
    const std::uintmax_t input_size =
        result.ok ? result.output_size : file_size_of(in);
    if (!result.started || !result.ok || input_size == 0) {
      std::string note;
      if (!result.started)
        note = result.error.empty() ? "could not start" : result.error;
      else if (!result.ok)
        note = "exit " + std::to_string(result.exit_code);
      else
        note = "empty output";
      std::error_code ec;
      std::filesystem::remove(in, ec);
      commit(task.group, task.index, PointStatus::InputError, 0, 0,
             static_cast<int>(result.exit_code), note);
      return;
    }
    if (!has_answers) {
      commit(task.group, task.index, PointStatus::Done, input_size, 0, 0);
      return;
    }
    commit(task.group, task.index, PointStatus::NoAnswer, input_size, 0, 0);
  }

  if (!has_answers)
    return;

  RunFileOption run;
  run.exe = ans_exe;
  run.stdin_path = in;
  run.stdout_path = ans;
  run.work_dir = ans.parent_path();
  run.on_started = register_job;

  const RunFileResult result = run_to_files(run);
  release_job();

  const std::uintmax_t input_size = file_size_of(in);
  const std::uintmax_t answer_size =
      result.ok ? result.output_size : file_size_of(ans);
  std::string note;
  if (!result.ok)
    note = result.started
               ? "exit " + std::to_string(result.exit_code)
               : (result.error.empty() ? "could not start" : result.error);
  commit(task.group, task.index,
         result.ok ? PointStatus::Done : PointStatus::Crashed, input_size,
         answer_size, static_cast<int>(result.exit_code), note);
}

Generator::Generator() : impl_(new Impl()) {}
Generator::~Generator() { impl_->shutdown(); }

void Generator::set_setup(Setup setup) {
  std::lock_guard<std::mutex> lock(impl_->m);
  impl_->setup = std::move(setup);
}

const Setup &Generator::setup() const { return impl_->setup; }

void Generator::set_sources(std::filesystem::path input_src,
                            std::filesystem::path answer_src) {
  std::lock_guard<std::mutex> lock(impl_->m);
  impl_->input_src = std::move(input_src);
  impl_->answer_src = std::move(answer_src);
  impl_->built = false;
}

const std::filesystem::path &Generator::input_src() const {
  return impl_->input_src;
}

const std::filesystem::path &Generator::answer_src() const {
  return impl_->answer_src;
}

bool Generator::build(std::string &error) {
  Setup setup;
  std::filesystem::path input_src;
  std::filesystem::path answer_src;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    setup = impl_->setup;
    input_src = impl_->input_src;
    answer_src = impl_->answer_src;
  }

  if (input_src.empty()) {
    error = "the input generator is required";
    return false;
  }

  const std::filesystem::path root = setup.coding_dir / "datagen";
  const std::filesystem::path build_root = root / "build";
  std::error_code ec;
  std::filesystem::create_directories(build_root, ec);
  if (ec) {
    error = "cannot create " + build_root.string() + ": " + ec.message();
    return false;
  }

  // preserve the session today
  {
    const auto now = std::filesystem::file_time_type::clock::now();
    for (const auto &entry : std::filesystem::directory_iterator(root, ec)) {
      const std::string name = entry.path().filename().string();
      if (name.rfind("session-", 0) != 0)
        continue;
      std::error_code stamp_error;
      const auto stamp =
          std::filesystem::last_write_time(entry.path(), stamp_error);
      if (stamp_error)
        continue;
      if (now - stamp > std::chrono::hours(24))
        std::filesystem::remove_all(entry.path(), stamp_error);
    }
  }

  const GeneratorBuild in =
      build_generator(input_src, build_root / "input.exe",
                      build_root / ".cache", setup.base, setup.args, "in");
  if (!in.ok) {
    error = "input generator: " + in.message;
    return false;
  }

  std::filesystem::path answer_exe;
  if (!answer_src.empty()) {
    const GeneratorBuild answer =
        build_generator(answer_src, build_root / "answer.exe",
                        build_root / ".cache", setup.base, setup.args, "ans");
    if (!answer.ok) {
      error = "answer generator: " + answer.message;
      return false;
    }
    answer_exe = answer.exe;
  }

  std::lock_guard<std::mutex> lock(impl_->m);
  impl_->build_root = build_root;
  impl_->cache_path = build_root / ".cache";
  impl_->input_exe = in.exe;
  impl_->answer_exe = answer_exe;
  impl_->answers = !answer_exe.empty();
  if (impl_->temp_root.empty()) {
    impl_->temp_root = root / ("session-" + session_stamp());
    std::filesystem::create_directories(impl_->temp_root, ec);
  }
  impl_->built = true;
  return true;
}

bool Generator::built() const {
  std::lock_guard<std::mutex> lock(impl_->m);
  return impl_->built;
}

bool Generator::answers_enabled() const {
  std::lock_guard<std::mutex> lock(impl_->m);
  return impl_->answers;
}

int Generator::add_group(std::size_t count, std::string opts,
                         std::string &error) {
  if (count == 0) {
    error = "count must be at least 1";
    return 0;
  }
  if (!built()) {
    error = "compile the generators first";
    return 0;
  }

  std::lock_guard<std::mutex> lock(impl_->m);
  auto group = std::make_shared<Impl::Group>();
  group->id = impl_->next_id++;
  group->name = "group" + std::to_string(group->id);
  group->opts = std::move(opts);
  group->points.resize(count);

  const std::filesystem::path dir =
      impl_->temp_root / ("g" + std::to_string(group->id));
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);

  for (std::size_t i = 0; i < count; ++i) {
    Point &p = group->points[i];
    p.seed = impl_->rng();
    p.in = dir / ("p" + std::to_string(i + 1) + ".in");
    p.ans = dir / ("p" + std::to_string(i + 1) + ".ans");
    p.status = PointStatus::WaitingInput;
  }

  const int id = group->id;
  impl_->groups.push_back(std::move(group));
  for (std::size_t i = 0; i < count; ++i)
    impl_->enqueue_locked(id, i, false);
  impl_->notify();
  return id;
}

bool Generator::remove_group(int id) {
  std::vector<HANDLE> handles;
  std::filesystem::path dir;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    auto it = std::find_if(impl_->groups.begin(), impl_->groups.end(),
                           [&](const auto &g) { return g->id == id; });
    if (it == impl_->groups.end())
      return false;
    (*it)->dead = true;
    dir = impl_->temp_root / ("g" + std::to_string(id));
    for (auto &item : impl_->running)
      if (item.first.first == id)
        handles.push_back(item.second);
    for (auto &item : impl_->running)
      if (item.first.first == id)
        item.second = nullptr;
    impl_->groups.erase(it);
  }
  for (HANDLE handle : handles) {
    if (handle != nullptr) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
  }
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
  return true;
}

bool Generator::move_group(int id, int delta) {
  std::lock_guard<std::mutex> lock(impl_->m);
  auto it = std::find_if(impl_->groups.begin(), impl_->groups.end(),
                         [&](const auto &g) { return g->id == id; });
  if (it == impl_->groups.end())
    return false;
  const std::ptrdiff_t index = it - impl_->groups.begin();
  const std::ptrdiff_t target = index + delta;
  if (target < 0 || target >= static_cast<std::ptrdiff_t>(impl_->groups.size()))
    return false;
  std::swap(impl_->groups[index], impl_->groups[target]);
  return true;
}

bool Generator::resize_group(int id, std::size_t count, std::string *error) {
  if (count == 0) {
    if (error != nullptr)
      *error = "count must be at least 1";
    return false;
  }
  std::vector<HANDLE> handles;
  std::vector<std::filesystem::path> drop_files;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    std::shared_ptr<Impl::Group> g = impl_->find_locked(id);
    if (!g)
      return false;

    const std::size_t old = g->points.size();
    if (count > old) {
      g->points.resize(count);
      const std::filesystem::path dir =
          impl_->temp_root / ("g" + std::to_string(id));
      for (std::size_t i = old; i < count; ++i) {
        Point &p = g->points[i];
        p.seed = impl_->rng();
        p.in = dir / ("p" + std::to_string(i + 1) + ".in");
        p.ans = dir / ("p" + std::to_string(i + 1) + ".ans");
        p.status = PointStatus::WaitingInput;
        impl_->enqueue_locked(id, i, false);
      }
      impl_->notify();
      return true;
    }
    if (count == old)
      return true;

    for (std::size_t i = count; i < old; ++i) {
      drop_files.push_back(g->points[i].in);
      drop_files.push_back(g->points[i].ans);
    }
    for (auto &item : impl_->running) {
      if (item.first.first == id && item.first.second >= count) {
        handles.push_back(item.second);
        item.second = nullptr;
      }
    }
    g->points.resize(count);
  }
  for (HANDLE handle : handles) {
    if (handle != nullptr) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
  }
  std::error_code ec;
  for (const auto &path : drop_files)
    std::filesystem::remove(path, ec);
  return true;
}

bool Generator::set_opts(int id, std::string opts, bool reprocess) {
  std::vector<std::filesystem::path> files;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    std::shared_ptr<Impl::Group> g = impl_->find_locked(id);
    if (!g)
      return false;
    g->opts = std::move(opts);
    if (!reprocess)
      return true;
    for (std::size_t i = 0; i < g->points.size(); ++i) {
      g->points[i].status = PointStatus::WaitingInput;
      g->points[i].in_size = 0;
      g->points[i].ans_size = 0;
      files.push_back(g->points[i].in);
      files.push_back(g->points[i].ans);
      impl_->enqueue_locked(id, i, false);
    }
    impl_->notify();
  }
  std::error_code ec;
  for (const auto &path : files)
    std::filesystem::remove(path, ec);
  return true;
}

bool Generator::rename_group(int id, std::string name, std::string &error) {
  if (name.empty()) {
    error = "name cannot be empty";
    return false;
  }
  std::lock_guard<std::mutex> lock(impl_->m);
  for (auto &g : impl_->groups)
    if (g->id != id && g->name == name) {
      error = "name already used by another group";
      return false;
    }
  std::shared_ptr<Impl::Group> g = impl_->find_locked(id);
  if (!g)
    return false;
  g->name = std::move(name);
  return true;
}

bool Generator::name_taken(const std::string &name, int except_id) const {
  std::lock_guard<std::mutex> lock(impl_->m);
  for (const auto &g : impl_->groups)
    if (g->id != except_id && g->name == name)
      return true;
  return false;
}

void Generator::kill_group(int id) {
  std::vector<HANDLE> handles;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    for (auto &item : impl_->running) {
      if (item.first.first == id) {
        handles.push_back(item.second);
        item.second = nullptr;
      }
    }
  }
  for (HANDLE handle : handles) {
    if (handle != nullptr) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
  }
}

void Generator::kill_all() {
  std::vector<HANDLE> handles;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    for (auto &item : impl_->running) {
      handles.push_back(item.second);
      item.second = nullptr;
    }
  }
  for (HANDLE handle : handles) {
    if (handle != nullptr) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
  }
}

void Generator::rerun_group(int id, bool include_done) {
  std::vector<std::filesystem::path> stale;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    std::shared_ptr<Impl::Group> g = impl_->find_locked(id);
    if (!g)
      return;
    for (std::size_t i = 0; i < g->points.size(); ++i) {
      Point &p = g->points[i];
      if (!include_done && p.status == PointStatus::Done)
        continue;
      const bool needs_input =
          include_done || p.status == PointStatus::InputError ||
          p.status == PointStatus::WaitingInput || p.in_size == 0;
      if (needs_input) {
        p.status = PointStatus::WaitingInput;
        p.in_size = 0;
        p.ans_size = 0;
        stale.push_back(p.in);
        stale.push_back(p.ans);
      } else {
        p.status = PointStatus::NoAnswer;
        stale.push_back(p.ans);
      }
      impl_->enqueue_locked(id, i, !needs_input);
    }
    impl_->notify();
  }
  std::error_code ec;
  for (const auto &path : stale)
    std::filesystem::remove(path, ec);
}

void Generator::rerun_all() {
  std::vector<int> ids;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    for (const auto &g : impl_->groups)
      ids.push_back(g->id);
  }
  for (int id : ids)
    rerun_group(id, false);
}

Snapshot Generator::snapshot(int selected_id) const {
  Snapshot out;
  std::lock_guard<std::mutex> lock(impl_->m);
  out.built = impl_->built;
  out.last_error = impl_->last_error;

  for (const auto &g : impl_->groups) {
    GroupView view;
    view.id = g->id;
    view.name = g->name;
    view.count = g->points.size();
    view.opts = g->opts;
    for (const auto &p : g->points) {
      out.total += 1;
      switch (p.status) {
      case PointStatus::Done:
        view.done += 1;
        out.done += 1;
        break;
      case PointStatus::InputError:
      case PointStatus::Crashed:
        view.failed += 1;
        out.failed += 1;
        break;
      case PointStatus::Running:
        view.running += 1;
        break;
      default:
        break;
      }
    }
    out.groups.push_back(std::move(view));
  }

  std::shared_ptr<Impl::Group> selected = impl_->find_locked(selected_id);
  if (selected)
    out.points = selected->points;

  out.busy = !impl_->running.empty();
  return out;
}

bool Generator::busy() const {
  std::lock_guard<std::mutex> lock(impl_->m);
  return !impl_->running.empty();
}

IntegratePlan Generator::integrate_plan() const {
  IntegratePlan plan;
  std::lock_guard<std::mutex> lock(impl_->m);
  for (const auto &g : impl_->groups) {
    for (const auto &p : g->points) {
      plan.total += 1;
      if (p.status != PointStatus::Done)
        plan.invalid += 1;
      else if (file_size_of(p.in) == 0 ||
               (impl_->answers && file_size_of(p.ans) == 0))
        plan.missing += 1;
    }
  }
  if (plan.total == 0) {
    plan.message = "no test points yet";
    return plan;
  }
  std::size_t width = 1;
  for (std::size_t n = plan.total; n >= 10; n /= 10)
    width += 1;
  plan.width = width;
  plan.ready = plan.invalid == 0 && plan.missing == 0;
  if (!plan.ready)
    plan.message = "some points are not finished";
  return plan;
}

bool Generator::remove_invalid() {
  std::vector<HANDLE> handles;
  std::vector<std::filesystem::path> files;
  {
    std::lock_guard<std::mutex> lock(impl_->m);
    for (auto &g : impl_->groups) {
      std::vector<Point> kept;
      kept.reserve(g->points.size());
      for (std::size_t i = 0; i < g->points.size(); ++i) {
        if (g->points[i].status == PointStatus::Done) {
          kept.push_back(std::move(g->points[i]));
          continue;
        }
        files.push_back(g->points[i].in);
        files.push_back(g->points[i].ans);
        auto it = impl_->running.find({g->id, i});
        if (it != impl_->running.end()) {
          handles.push_back(it->second);
          it->second = nullptr;
        }
      }
      g->points = std::move(kept);
    }
    impl_->groups.erase(
        std::remove_if(impl_->groups.begin(), impl_->groups.end(),
                       [](const auto &g) { return g->points.empty(); }),
        impl_->groups.end());
  }
  for (HANDLE handle : handles) {
    if (handle != nullptr) {
      ::TerminateJobObject(handle, 1);
      ::CloseHandle(handle);
    }
  }
  std::error_code ec;
  for (const auto &path : files)
    std::filesystem::remove(path, ec);
  return true;
}

bool Generator::export_to(const std::filesystem::path &target, bool overwrite,
                          std::string &error) {
  const IntegratePlan plan = integrate_plan();
  if (!plan.ready) {
    error = plan.message;
    return false;
  }

  std::error_code ec;
  if (std::filesystem::exists(target, ec)) {
    const bool empty = std::filesystem::is_empty(target, ec);
    if (!empty) {
      if (!overwrite) {
        error = "target folder is not empty";
        return false;
      }
      std::filesystem::remove_all(target, ec);
    }
  }
  std::filesystem::create_directories(target, ec);
  if (ec) {
    error = "cannot create " + target.string() + ": " + ec.message();
    return false;
  }

  std::lock_guard<std::mutex> lock(impl_->m);
  const std::string prefix = impl_->setup.prefix;
  const bool answers = impl_->answers;
  std::size_t index = 0;
  for (const auto &g : impl_->groups) {
    for (const auto &p : g->points) {
      ++index;
      const std::string stem = numbered(prefix, index, plan.width, "");
      if (!move_file(p.in, target / (stem + ".in"), error))
        return false;
      if (answers && !move_file(p.ans, target / (stem + ".ans"), error))
        return false;
    }
  }
  impl_->groups.clear();
  const std::filesystem::path session = impl_->temp_root;
  impl_->temp_root.clear();
  std::error_code cleanup_error;
  if (!session.empty())
    std::filesystem::remove_all(session, cleanup_error);
  return true;
}

std::filesystem::path Generator::temp_dir() const {
  std::lock_guard<std::mutex> lock(impl_->m);
  return impl_->temp_root;
}

void Generator::set_progress_callback(std::function<void()> callback) {
  std::lock_guard<std::mutex> lock(impl_->m);
  impl_->progress = std::move(callback);
}

void Generator::shutdown() { impl_->shutdown(); }

} // namespace datagen
} // namespace coding

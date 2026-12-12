#ifndef DATAGEN_DATA_GEN_HPP
#define DATAGEN_DATA_GEN_HPP

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace coding {
namespace datagen {

enum class PointStatus {
  WaitingInput,
  InputError,
  NoAnswer,
  Running,
  Done,
  Crashed // RE or be killed
};

const char *status_name(PointStatus status);
bool status_terminal(PointStatus status);

struct Point {
  std::uint64_t seed{0};
  std::filesystem::path in;
  std::filesystem::path ans;
  PointStatus status{PointStatus::WaitingInput};
  std::uintmax_t in_size{0};
  std::uintmax_t ans_size{0};
  int exit_code{0};
  std::string note;
};

struct GroupView {
  int id{0};
  std::string name;
  std::size_t count{0};
  std::string opts;
  std::size_t done{0};
  std::size_t failed{0};
  std::size_t running{0};
};

struct Snapshot {
  std::vector<GroupView> groups;
  std::vector<Point> points;
  std::size_t total{0};
  std::size_t done{0};
  std::size_t failed{0};
  bool busy{false};
  bool built{false};
  std::string last_error;
};

struct Setup {
  std::filesystem::path config_path;
  std::filesystem::path base;
  std::filesystem::path coding_dir;
  std::vector<std::string> args;
  std::size_t threads{4};
  std::string prefix{"data"};
};

struct IntegratePlan {
  std::size_t total{0};
  std::size_t width{1};
  std::size_t invalid{0};
  std::size_t missing{0};
  bool ready{false};
  std::string message;
};

class Generator {
public:
  Generator();
  ~Generator();
  Generator(const Generator &) = delete;
  Generator &operator=(const Generator &) = delete;

  void set_setup(Setup setup);
  const Setup &setup() const;

  void set_sources(std::filesystem::path input_src,
                   std::filesystem::path answer_src);
  const std::filesystem::path &input_src() const;
  const std::filesystem::path &answer_src() const;

  bool build(std::string &error);
  bool built() const;
  bool answers_enabled() const;

  int add_group(std::size_t count, std::string opts, std::string &error);
  bool remove_group(int id);
  bool move_group(int id, int delta);
  bool resize_group(int id, std::size_t count, std::string *error);
  bool set_opts(int id, std::string opts, bool reprocess);
  bool rename_group(int id, std::string name, std::string &error);
  bool name_taken(const std::string &name, int except_id) const;

  void kill_group(int id);
  void kill_all();
  void rerun_group(int id, bool include_done);
  void rerun_all();

  Snapshot snapshot(int selected_id) const;
  bool busy() const;

  IntegratePlan integrate_plan() const;
  bool remove_invalid();
  bool export_to(const std::filesystem::path &target, bool overwrite,
                 std::string &error);

  std::filesystem::path temp_dir() const;
  void set_progress_callback(std::function<void()> callback);
  void shutdown();

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace datagen
} // namespace coding

#endif // DATAGEN_DATA_GEN_HPP

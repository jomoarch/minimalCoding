#ifndef DATAGEN_RUN_TO_FILE_HPP
#define DATAGEN_RUN_TO_FILE_HPP

#include <windows.h>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace coding {
namespace datagen {

struct RunFileOption {
  std::filesystem::path exe;
  std::vector<std::string> args;
  std::filesystem::path stdin_path;
  std::filesystem::path stdout_path;
  std::filesystem::path work_dir;
  std::function<void(HANDLE job)> on_started;
};

struct RunFileResult {
  bool started{false};
  bool ok{false};
  unsigned long exit_code{0};
  std::string error;
};

[[nodiscard]] RunFileResult run_to_files(const RunFileOption &opt);

} // namespace datagen
} // namespace coding

#endif // DATAGEN_RUN_TO_FILE_HPP

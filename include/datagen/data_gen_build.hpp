#ifndef DATAGEN_DATA_GEN_BUILD_HPP
#define DATAGEN_DATA_GEN_BUILD_HPP

#include <filesystem>
#include <string>
#include <vector>

namespace coding {
namespace datagen {

struct GeneratorBuild {
  bool ok{false};
  std::filesystem::path exe;
  std::string message;
};

[[nodiscard]] GeneratorBuild build_generator(
    const std::filesystem::path &source,
    const std::filesystem::path &output_exe,
    const std::filesystem::path &cache_path, const std::filesystem::path &base,
    const std::vector<std::string> &args, const std::string &cache_suffix);

[[nodiscard]] std::vector<std::string>
force_cxx17(std::vector<std::string> args);

} // namespace datagen
} // namespace coding

#endif // DATAGEN_DATA_GEN_BUILD_HPP

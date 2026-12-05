#include "datagen/data_gen_build.hpp"

#include "app/builder.hpp"
#include "base/hash.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

namespace coding {
namespace datagen {

namespace {

int std_version(const std::string &arg) {
  std::size_t pos = std::string::npos;
  if (arg.rfind("-std=", 0) == 0)
    pos = 5;
  else if (arg.rfind("/std:", 0) == 0)
    pos = 5;
  if (pos == std::string::npos)
    return 0;

  const std::string rest = arg.substr(pos);
  int digits = 0;
  for (std::size_t i = 0; i < rest.size(); ++i) {
    if (std::isdigit(static_cast<unsigned char>(rest[i]))) {
      digits = digits * 10 + (rest[i] - '0');
      continue;
    }
    if (rest.compare(i, 2, "1z") == 0)
      return 17;
    if (rest.compare(i, 2, "1y") == 0)
      return 14;
    if (rest.compare(i, 2, "2a") == 0)
      return 20;
    if (rest.compare(i, 2, "2b") == 0)
      return 23;
    if (rest.compare(i, 2, "2c") == 0)
      return 26;
    break;
  }
  return digits;
}

std::string join_args(const std::vector<std::string> &args) {
  std::string out;
  for (const std::string &a : args) {
    out += a;
    out.push_back('\n');
  }
  return out;
}

std::string digest(const std::string &text) {
  hash::Sha256 hasher;
  hasher.write(reinterpret_cast<const unsigned char *>(text.data()),
               text.size());
  return hasher.hex();
}

} // namespace

std::vector<std::string> force_cxx17(std::vector<std::string> args) {
  std::vector<std::string> out;
  bool have = false;
  for (std::string &arg : args) {
    const int version = std_version(arg);
    if (version != 0) {
      if (version >= 17) {
        out.push_back(arg);
        have = true;
      }
      continue;
    }
    out.push_back(arg);
  }
  if (!have)
    out.push_back("-std=c++17");
  return out;
}

GeneratorBuild build_generator(const std::filesystem::path &source,
                               const std::filesystem::path &output_exe,
                               const std::filesystem::path &cache_path,
                               const std::filesystem::path &base,
                               const std::vector<std::string> &args,
                               const std::string &cache_suffix) {
  GeneratorBuild out;

  std::error_code ec;
  if (!std::filesystem::exists(source, ec)) {
    out.message = "source not found: " + source.string();
    return out;
  }
  if (source.extension() != ".cpp") {
    out.message = "not a .cpp file: " + source.string();
    return out;
  }

  std::string source_sha;
  if (!hash::file_sha256(source, source_sha)) {
    out.message = "cannot hash the source: " + source.string();
    return out;
  }

  const std::vector<std::string> compile_args = force_cxx17(args);

  BuildOption opt;
  opt.source_path = source;
  opt.output_path = output_exe;
  opt.args = compile_args;
  opt.base = base;
  opt.cache_path = cache_path;
  opt.cache_key = "datagen|" + cache_suffix + "|" + source_sha + "|" +
                  digest(join_args(compile_args));

  if (!output_exe.parent_path().empty())
    std::filesystem::create_directories(output_exe.parent_path(), ec);

  const BuildResult built = ensure_built(opt);
  if (!built) {
    out.message = built.message;
    return out;
  }
  out.ok = true;
  out.exe = output_exe;
  out.message = built.reason;
  return out;
}

} // namespace datagen
} // namespace coding

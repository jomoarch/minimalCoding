#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "batch_ui/dialogs.hpp"

#include "app/folder_picker.hpp"
#include "io/source.hpp"

#include <windows.h>
#include <commdlg.h>

#include <fstream>
#include <string>

namespace coding {
namespace batch_ui {

namespace {

std::filesystem::path source_cache_file(const AppConfig &config) {
  const std::filesystem::path dir =
      config.coding_dir.empty() ? config.base / ".coding" : config.coding_dir;
  return dir / "batch_source_dir.cache";
}

std::filesystem::path load_source_dir(const AppConfig &config) {
  std::ifstream in(source_cache_file(config), std::ios::binary);
  if (!in)
    return {};
  std::string line;
  std::getline(in, line);
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                           line.back() == ' ' || line.back() == '\t'))
    line.pop_back();
  if (line.empty())
    return {};
  try {
    return std::filesystem::u8path(line);
  } catch (...) {
    return {};
  }
}

void save_source_dir(const AppConfig &config,
                     const std::filesystem::path &dir) {
  const std::filesystem::path file = source_cache_file(config);
  std::error_code ec;
  if (!file.parent_path().empty())
    std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (!out)
    return;
  std::string utf8;
  try {
    utf8 = dir.u8string();
  } catch (...) {
    return;
  }
  out.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
}

} // namespace

std::filesystem::path default_source_path(const AppConfig &config) {
  const std::filesystem::path target =
      config.source_path.empty() ? config.base / "src" : config.source_path;
  const SourceResult picked = pick_source(target);
  if (picked)
    return picked.source.path;
  return target;
}

std::filesystem::path default_cases_path(const AppConfig &config) {
  std::error_code ec;
  const std::filesystem::path initial = app::initial_batch_dir(config);
  if (!initial.empty() && std::filesystem::is_directory(initial, ec))
    return initial;
  return config.base;
}

std::filesystem::path
source_browse_start(const AppConfig &config,
                    const std::filesystem::path &current_source) {
  std::error_code ec;
  const std::filesystem::path cached = load_source_dir(config);
  if (!cached.empty() && std::filesystem::is_directory(cached, ec))
    return cached;

  if (!current_source.empty()) {
    const std::filesystem::path dir =
        std::filesystem::is_directory(current_source, ec)
            ? current_source
            : current_source.parent_path();
    if (!dir.empty() && std::filesystem::is_directory(dir, ec))
      return dir;
  }

  if (std::filesystem::is_directory(config.source_path, ec))
    return config.source_path;
  return config.base / "src";
}

std::filesystem::path
cases_browse_start(const AppConfig &config,
                   const std::filesystem::path &current_cases) {
  std::error_code ec;
  if (!current_cases.empty() &&
      std::filesystem::is_directory(current_cases, ec))
    return current_cases;
  const std::filesystem::path initial = app::initial_batch_dir(config);
  if (!initial.empty() && std::filesystem::is_directory(initial, ec))
    return initial;
  return config.base;
}

void remember_source_dir(const AppConfig &config,
                         const std::filesystem::path &source_file) {
  const std::filesystem::path dir = source_file.parent_path();
  if (dir.empty())
    return;
  save_source_dir(config, dir);
}

bool pick_source_file(const AppConfig &config,
                      const std::filesystem::path &current_source,
                      std::filesystem::path &out, std::string &error) {
  out.clear();
  error.clear();

  const std::filesystem::path start =
      source_browse_start(config, current_source);

  wchar_t buffer[32768]{};
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = L"C++ source (*.cpp)\0*.cpp\0All files (*.*)\0*.*\0";
  ofn.lpstrFile = buffer;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buffer));
  ofn.lpstrTitle = L"batch source file";
  const std::wstring start_wide = start.wstring();
  if (!start_wide.empty())
    ofn.lpstrInitialDir = start_wide.c_str();
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

  if (!::GetOpenFileNameW(&ofn)) {
    // A zero extended error means the user cancelled; anything else is real.
    if (::CommDlgExtendedError() != 0)
      error = "the file picker failed";
    return false;
  }

  out = std::filesystem::path(buffer);
  return true;
}

bool pick_cases_folder(const AppConfig &config,
                       const std::filesystem::path &current_cases,
                       std::filesystem::path &out, std::string &error) {
  out.clear();
  error.clear();
  const std::filesystem::path start = cases_browse_start(config, current_cases);
  return app::pick_folder(L"batch cases folder", start, out, error);
}

} // namespace batch_ui
} // namespace coding

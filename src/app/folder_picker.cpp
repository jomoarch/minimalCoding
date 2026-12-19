#include "app/folder_picker.hpp"

#include <windows.h>

#include <shobjidl.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace coding {
namespace app {

std::filesystem::path batch_cache_file(const AppConfig &cfg) {
  const std::filesystem::path dir =
      cfg.coding_dir.empty() ? cfg.base / ".coding" : cfg.coding_dir;
  return dir / "last_batch_dir.cache";
}

std::filesystem::path initial_batch_dir(const AppConfig &cfg) {
  std::ifstream in(batch_cache_file(cfg), std::ios::binary);
  if (in) {
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                             line.back() == ' ' || line.back() == '\t'))
      line.pop_back();
    if (!line.empty()) {
      std::error_code ec;
      std::filesystem::path cached;
      try {
        cached = std::filesystem::u8path(line);
      } catch (...) {
        return cfg.base;
      }
      if (std::filesystem::is_directory(cached, ec))
        return cached;
    }
  }
  return cfg.base;
}

void remember_batch_dir(const AppConfig &cfg,
                        const std::filesystem::path &dir) {
  const std::filesystem::path file = batch_cache_file(cfg);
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

bool pick_folder(const std::wstring &title,
                 const std::filesystem::path &initial,
                 std::filesystem::path &out, std::string &error) {
  out.clear();

  IFileOpenDialog *dialog = nullptr;
  HRESULT hr = ::CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                  CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
  if (FAILED(hr) || dialog == nullptr) {
    error = "cannot create the folder picker";
    return false;
  }

  DWORD options = 0;
  if (SUCCEEDED(dialog->GetOptions(&options))) {
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                       FOS_PATHMUSTEXIST);
  }
  dialog->SetTitle(title.c_str());

  if (!initial.empty()) {
    IShellItem *start = nullptr;
    if (SUCCEEDED(::SHCreateItemFromParsingName(initial.c_str(), nullptr,
                                                IID_PPV_ARGS(&start)))) {
      dialog->SetFolder(start);
      start->Release();
    }
  }

  hr = dialog->Show(::GetConsoleWindow());
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    dialog->Release();
    return false;
  }
  if (FAILED(hr)) {
    dialog->Release();
    error = "the folder picker failed";
    return false;
  }

  IShellItem *result = nullptr;
  if (FAILED(dialog->GetResult(&result)) || result == nullptr) {
    dialog->Release();
    error = "no folder was selected";
    return false;
  }

  PWSTR path = nullptr;
  if (FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &path)) ||
      path == nullptr) {
    result->Release();
    dialog->Release();
    error = "cannot read the selected folder";
    return false;
  }

  out = std::filesystem::path(path);
  ::CoTaskMemFree(path);
  result->Release();
  dialog->Release();
  return true;
}

} // namespace app
} // namespace coding

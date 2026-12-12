#include "screen_internal.hpp"

#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace coding {
namespace datagen {

std::string human_size(std::uintmax_t bytes) {
  static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 4) {
    value /= 1024.0;
    ++unit;
  }
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), unit == 0 ? "%.0f %s" : "%.1f %s",
                value, units[unit]);
  return buffer;
}

std::string to_utf8(const wchar_t *wide, int units) {
  if (wide == nullptr || units <= 0)
    return {};
  const int bytes = ::WideCharToMultiByte(CP_UTF8, 0, wide, units, nullptr, 0,
                                          nullptr, nullptr);
  if (bytes <= 0)
    return {};
  std::string out(static_cast<std::size_t>(bytes), '\0');
  ::WideCharToMultiByte(CP_UTF8, 0, wide, units, out.data(), bytes, nullptr,
                        nullptr);
  return out;
}

std::string pick_file(const wchar_t *title,
                      const std::filesystem::path &initial_dir) {
  wchar_t buffer[32768]{};
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.lpstrFilter = L"C++ source (*.cpp)\0*.cpp\0All files (*.*)\0*.*\0";
  ofn.lpstrFile = buffer;
  ofn.nMaxFile = static_cast<DWORD>(std::size(buffer));
  ofn.lpstrTitle = title;
  const std::wstring start = initial_dir.wstring();
  if (!start.empty())
    ofn.lpstrInitialDir = start.c_str();
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  if (!::GetOpenFileNameW(&ofn))
    return {};
  return to_utf8(buffer, static_cast<int>(std::wcslen(buffer)));
}

// SHBrowseForFolder has not lpstrInitialDir,so use BFFM_SETSELECTION
int CALLBACK browse_select_callback(HWND hwnd, UINT message, LPARAM,
                                    LPARAM data) {
  if (message == BFFM_INITIALIZED && data != 0)
    ::SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
  return 0;
}

std::string pick_folder(const wchar_t *title,
                        const std::filesystem::path &initial_dir) {
  wchar_t buffer[32768]{};
  const std::wstring start = initial_dir.wstring();
  BROWSEINFOW info{};
  info.lpszTitle = title;
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  if (!start.empty()) {
    info.lpfn = browse_select_callback;
    info.lParam = reinterpret_cast<LPARAM>(start.c_str());
  }
  LPITEMIDLIST id = ::SHBrowseForFolderW(&info);
  if (id == nullptr)
    return {};
  const bool ok = ::SHGetPathFromIDListW(id, buffer) != FALSE;
  ::CoTaskMemFree(id);
  return ok ? to_utf8(buffer, static_cast<int>(std::wcslen(buffer)))
            : std::string();
}

std::string path_text(const std::filesystem::path &path) {
  return path.empty() ? std::string("(none)") : path.string();
}

std::filesystem::path datagen_cache_dir(const Setup &setup) {
  const std::filesystem::path dir =
      setup.coding_dir.empty() ? setup.base / ".coding" : setup.coding_dir;
  return dir / "datagen";
}

std::filesystem::path source_cache_file(const Setup &setup, bool answer) {
  return datagen_cache_dir(setup) /
         (answer ? "answer_src.cache" : "input_src.cache");
}

std::string load_source_cache(const Setup &setup, bool answer) {
  std::ifstream in(source_cache_file(setup, answer), std::ios::binary);
  if (!in)
    return {};
  std::string line;
  std::getline(in, line);
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n' ||
                           line.back() == ' ' || line.back() == '\t'))
    line.pop_back();
  if (line.empty())
    return {};
  std::error_code ec;
  std::filesystem::path path;
  try {
    path = std::filesystem::u8path(line);
  } catch (...) {
    return {};
  }
  if (!std::filesystem::is_regular_file(path, ec))
    return {};
  return line;
}

void save_source_cache(const Setup &setup, bool answer,
                       const std::string &path) {
  std::error_code ec;
  const std::filesystem::path file = source_cache_file(setup, answer);
  if (path.empty()) {
    std::filesystem::remove(file, ec);
    return;
  }
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary);
  if (out)
    out << path;
}

std::filesystem::path browse_start(const Setup &setup,
                                   const std::string &cached) {
  std::error_code ec;
  if (!cached.empty()) {
    try {
      const std::filesystem::path path = std::filesystem::u8path(cached);
      const std::filesystem::path dir = path.parent_path();
      if (!dir.empty() && std::filesystem::is_directory(dir, ec))
        return dir;
    } catch (...) {
    }
  }
  return setup.base;
}

std::string digits_of(std::size_t value) {
  std::ostringstream oss;
  oss << value;
  return oss.str();
}

std::size_t utf8_length(unsigned char lead) {
  if ((lead & 0x80u) == 0)
    return 1;
  if ((lead & 0xE0u) == 0xC0u)
    return 2;
  if ((lead & 0xF0u) == 0xE0u)
    return 3;
  if ((lead & 0xF8u) == 0xF0u)
    return 4;
  return 1;
}

std::string fit_cells(const std::string &utf8, std::size_t width) {
  std::string out;
  std::size_t used = 0;
  std::size_t i = 0;
  while (i < utf8.size()) {
    const std::size_t length = utf8_length(static_cast<unsigned char>(utf8[i]));
    if (i + length > utf8.size())
      break;
    const std::string ch = utf8.substr(i, length);
    const std::size_t cells = coding::text::display_width(ch);
    if (used + cells > width) {
      out += "…";
      ++used;
      break;
    }
    out += ch;
    used += cells;
    i += length;
  }
  while (used < width) {
    out.push_back(' ');
    ++used;
  }
  return out;
}

bool parse_count(const std::string &text, std::size_t &out) {
  if (text.empty())
    return false;
  std::size_t value = 0;
  for (char c : text) {
    if (c < '0' || c > '9')
      return false;
    value = value * 10 + static_cast<std::size_t>(c - '0');
    if (value > 100000)
      return false;
  }
  if (value == 0)
    return false;
  out = value;
  return true;
}

std::filesystem::path suggest_suffix(const std::filesystem::path &target) {
  const std::filesystem::path parent = target.parent_path();
  const std::string stem = target.filename().string();
  for (int i = 1; i < 10000; ++i) {
    const std::filesystem::path candidate =
        parent / (stem + "_" + std::to_string(i));
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec))
      return candidate;
  }
  return target;
}

Component flat_button(ConstStringRef label, std::function<void()> on_click) {
  ButtonOption option;
  option.label = label;
  option.on_click = std::move(on_click);
  option.transform = [](const EntryState &state) {
    Element element = text(std::string("[") + state.label + "]");
    if (state.focused)
      element = element | inverted;
    return element;
  };
  return Button(option);
}

Element at_position(Element content, int x, int y) {
  if (x < 0)
    x = 0;
  if (y < 0)
    y = 0;
  Elements rows;
  if (y > 0)
    rows.push_back(text("") | size(HEIGHT, EQUAL, y));
  Elements cols;
  if (x > 0)
    cols.push_back(text("") | size(WIDTH, EQUAL, x));
  cols.push_back(std::move(content));
  rows.push_back(hbox(std::move(cols)));
  return vbox(std::move(rows));
}

int group_at_row(const Snapshot &snap, int row) {
  if (row < 0 || row >= static_cast<int>(snap.groups.size()))
    return 0;
  return snap.groups[static_cast<std::size_t>(row)].id;
}

const GroupView *find_group(const Snapshot &snap, int id) {
  for (const GroupView &g : snap.groups)
    if (g.id == id)
      return &g;
  return nullptr;
}

Element status_cell(PointStatus status, int width) {
  Element cell = text(fit_cells(status_name(status),
                                static_cast<std::size_t>(std::max(4, width))));
  switch (status) {
  case PointStatus::Done:
    return cell | color(Color::Green);
  case PointStatus::InputError:
  case PointStatus::Crashed:
    return cell | color(Color::Red);
  case PointStatus::Running:
    return cell | color(Color::Yellow);
  default:
    return cell | color(Color::GrayDark);
  }
}

} // namespace datagen
} // namespace coding

#ifndef APP_FOLDER_PICKER_HPP
#define APP_FOLDER_PICKER_HPP

// Folder picker + the "last batch directory" cache shared by cg_t and cg_b.

#include "io/config.hpp"

#include <filesystem>
#include <string>

namespace coding {
namespace app {

[[nodiscard]] bool pick_folder(const std::wstring &title,
                               const std::filesystem::path &initial,
                               std::filesystem::path &out, std::string &error);

[[nodiscard]] std::filesystem::path initial_batch_dir(const AppConfig &cfg);
void remember_batch_dir(const AppConfig &cfg, const std::filesystem::path &dir);

} // namespace app
} // namespace coding

#endif // APP_FOLDER_PICKER_HPP

#ifndef BATCH_UI_DIALOGS_HPP
#define BATCH_UI_DIALOGS_HPP

// Windows pickers and startup/picker directory caches for the batch page.
// Cases use the existing last_batch_dir cache; source uses a new
// .coding/batch_source_dir cache.

#include "io/config.hpp"

#include <filesystem>
#include <string>

namespace coding {
namespace batch_ui {

// Newest .cpp of [compiler].source when it is a directory, the file itself
// when it is a .cpp, otherwise the raw configured path. This is used only to
// prefill the left input at startup.
std::filesystem::path default_source_path(const AppConfig &config);

// app::initial_batch_dir(config) when it exists, otherwise config.base.
std::filesystem::path default_cases_path(const AppConfig &config);

// Parent directory for the source picker: cached source directory if it still
// exists, else [compiler].source if it is a directory, else base/src.
std::filesystem::path
source_browse_start(const AppConfig &config,
                    const std::filesystem::path &current_source);

// Directory for the cases picker: current cases directory if it exists, else
// the last_batch_dir cache, else config.base.
std::filesystem::path
cases_browse_start(const AppConfig &config,
                   const std::filesystem::path &current_cases);

void remember_source_dir(const AppConfig &config,
                         const std::filesystem::path &source_file);

bool pick_source_file(const AppConfig &config,
                      const std::filesystem::path &current_source,
                      std::filesystem::path &out, std::string &error);

bool pick_cases_folder(const AppConfig &config,
                       const std::filesystem::path &current_cases,
                       std::filesystem::path &out, std::string &error);

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_DIALOGS_HPP

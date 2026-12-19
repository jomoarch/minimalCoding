#ifndef BATCH_UI_APP_HPP
#define BATCH_UI_APP_HPP

#include "io/config.hpp"

#include <filesystem>

namespace coding {
namespace batch_ui {

// Loads config.toml from the current directory, builds the FTXUI screen,
// components and controller, and runs the batch page until exit.
int run(int argc, char **argv);

// Same, but with an already loaded config and an optional initial cases
// directory (used by cg_t and by cg_b --dir).
int run(const AppConfig &config,
        const std::filesystem::path &initial_cases_dir = {});

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_APP_HPP

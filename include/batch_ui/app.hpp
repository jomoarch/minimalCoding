#ifndef BATCH_UI_APP_HPP
#define BATCH_UI_APP_HPP

namespace coding {
namespace batch_ui {

// Loads config.toml from the current directory, builds the FTXUI screen,
// components and controller, and runs the batch page until exit.
int run(int argc, char **argv);

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_APP_HPP

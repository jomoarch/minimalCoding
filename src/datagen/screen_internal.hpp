#ifndef CODING_DATAGEN_SCREEN_INTERNAL_HPP
#define CODING_DATAGEN_SCREEN_INTERNAL_HPP

// only used for UI of datagen

#include "base/text.hpp"
#include "datagen/data_gen.hpp"
#include "ftxui/component/component.hpp"
#include "ftxui/component/event.hpp"
#include "ftxui/dom/elements.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <set>
#include <string>

namespace coding {
namespace datagen {

using namespace ftxui;
using ftxui::text;

constexpr int kGroupListTop = 4;
constexpr int kToggleLeft = 20;
constexpr int kToggleRight = 22;

enum class Dialog {
  None,
  EditGroup,
  ConfirmEdit,
  TargetPolicy,
  ConfirmCleanup
};

struct AppState {
  Generator generator;
  int page{0}; // 0 setup, 1 generate, 2 integrate
  int tab{0};

  std::string prefix{"data"};
  std::string input_src;
  std::string answer_src;
  std::string setup_message;

  int selected{0};
  int selected_id{0};
  int left_scroll{0};
  int right_scroll{0};
  bool popup_open{false};
  int popup_index{0};
  int popup_x{0};
  int popup_y{0};
  bool dragging{false};
  int drag_row{-1};
  int drag_target{0};
  bool delete_mode{false};
  std::set<int> delete_sel;

  Dialog dialog{Dialog::None};
  int dialog_choice{0};
  bool edit_creating{false};
  int edit_id{0};
  std::string field_name;
  std::string field_count;
  std::string field_opts;
  std::string dialog_error;

  std::string pending_name;
  std::string pending_opts;
  std::size_t pending_count{0};

  std::string target;
  std::string save_label{"save"};
  std::string target_suggestion;
  bool exported{false};
  std::string page_message;
};

struct Views {
  Component prefix_in;
  Component input_in;
  Component answer_in;
  Component browse_input;
  Component browse_answer;
  Component compile;
  Component target_in;
  Component browse_target;
  Component save;
  Component edit_name;
  Component edit_count;
  Component edit_opts;
  Component edit_ok;
  Component edit_cancel;
  Component popup_kill;
  Component popup_rerun;
  Component popup_rerun_all;
  Component popup;
  Component group_add;
  Component group_remove;
  Component group_cancel;
  Component group_delete;
};

std::string human_size(std::uintmax_t bytes);
std::string path_text(const std::filesystem::path &path);
std::string digits_of(std::size_t value);
std::string fit_cells(const std::string &utf8, std::size_t width);
bool parse_count(const std::string &text, std::size_t &out);
Component flat_button(ConstStringRef label, std::function<void()> on_click);
Element at_position(Element content, int x, int y);
int group_at_row(const Snapshot &snap, int row);
const GroupView *find_group(const Snapshot &snap, int id);
Element status_cell(PointStatus status, int width);
std::filesystem::path suggest_suffix(const std::filesystem::path &target);
std::string pick_file(const wchar_t *title,
                      const std::filesystem::path &initial_dir = {});
std::filesystem::path datagen_cache_dir(const Setup &setup);
std::string load_source_cache(const Setup &setup, bool answer);
void save_source_cache(const Setup &setup, bool answer,
                       const std::string &path);
std::filesystem::path browse_start(const Setup &setup,
                                   const std::string &cached);
std::string pick_folder(const wchar_t *title,
                        const std::filesystem::path &initial_dir = {});

Element view_setup(AppState &state, Views &views);
Element view_generate(AppState &state, const Snapshot &snap, int term_w,
                      int term_h, Views &views);
Element view_integrate(AppState &state, const Snapshot &snap,
                       const IntegratePlan &plan, Views &views);
Element view_edit_dialog(AppState &state, Views &views);
Element view_confirm_edit(AppState &state);
Element view_target_policy(AppState &state);
Element view_confirm_cleanup(AppState &state);

void open_edit(AppState &state, const Snapshot &snap, bool create);
void submit_edit(AppState &state, const Snapshot &snap);
void apply_pending_edit(AppState &state);
void try_save(AppState &state);
void apply_target_policy(AppState &state);
bool handle_key(AppState &state, const Snapshot &snap, Event event);

void write_file(const std::filesystem::path &path, const char *text);
int render_page_preview(int render_page, int render_w, int render_h);
int selftest();

} // namespace datagen
} // namespace coding

#endif

#include "screen_internal.hpp"

#include <algorithm>
#include <string>

namespace coding {
namespace datagen {

void open_edit(AppState &state, const Snapshot &snap, bool create) {
  state.dialog = Dialog::EditGroup;
  state.edit_creating = create;
  state.dialog_error.clear();
  if (create) {
    int n = 1;
    std::string name;
    do {
      name = "group" + std::to_string(n++);
    } while (state.generator.name_taken(name, 0));
    state.edit_id = 0;
    state.field_name = name;
    state.field_count = "5";
    state.field_opts.clear();
    return;
  }
  const GroupView *g = find_group(snap, state.selected_id);
  if (g == nullptr)
    return;
  state.edit_id = g->id;
  state.field_name = g->name;
  state.field_count = digits_of(g->count);
  state.field_opts = g->opts;
}

void submit_edit(AppState &state, const Snapshot &snap) {
  std::size_t count = 0;
  if (!parse_count(state.field_count, count)) {
    state.dialog_error = "count must be a positive integer";
    return;
  }
  if (state.field_name.empty()) {
    state.dialog_error = "name cannot be empty";
    return;
  }
  if (state.generator.name_taken(state.field_name,
                                 state.edit_creating ? 0 : state.edit_id)) {
    state.dialog_error = "name already used by another group";
    return;
  }

  if (state.edit_creating) {
    std::string error;
    const int id = state.generator.add_group(count, state.field_opts, error);
    if (id == 0) {
      state.dialog_error = error;
      return;
    }
    state.generator.rename_group(id, state.field_name, error);
    state.selected_id = id;
    state.selected =
        static_cast<int>(state.generator.snapshot(id).groups.size()) - 1;
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }

  const GroupView *g = find_group(snap, state.edit_id);
  if (g == nullptr) {
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }
  const bool name_changed = state.field_name != g->name;
  const bool count_changed = count != g->count;
  const bool opts_changed = state.field_opts != g->opts;

  if (!count_changed && !opts_changed) {
    std::string error;
    if (name_changed)
      state.generator.rename_group(g->id, state.field_name, error);
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }
  if (count > g->count && !opts_changed) {
    std::string error;
    state.generator.resize_group(g->id, count, &error);
    if (name_changed)
      state.generator.rename_group(g->id, state.field_name, error);
    state.dialog = Dialog::None;
    state.tab = state.page;
    return;
  }

  state.pending_name = state.field_name;
  state.pending_count = count;
  state.pending_opts = state.field_opts;
  state.dialog = Dialog::ConfirmEdit;
  state.dialog_choice = 0;
}

void apply_pending_edit(AppState &state) {
  std::string error;
  state.generator.set_opts(state.edit_id, state.pending_opts, false);
  state.generator.resize_group(state.edit_id, state.pending_count, &error);
  state.generator.rename_group(state.edit_id, state.pending_name, error);
  state.generator.rerun_group(state.edit_id, true);
  state.dialog = Dialog::None;
  state.tab = state.page;
}

void try_save(AppState &state) {
  if (state.target.empty()) {
    state.page_message = "choose a target folder first";
    return;
  }
  std::error_code ec;
  const std::filesystem::path target = std::filesystem::u8path(state.target);
  const bool exists = std::filesystem::exists(target, ec);
  const bool empty = exists ? std::filesystem::is_empty(target, ec) : true;
  if (!exists || empty) {
    std::string error;
    if (!state.generator.export_to(target, false, error)) {
      state.page_message = error;
      return;
    }
    state.exported = true;
    state.save_label = "exit";
    state.page_message.clear();
    return;
  }
  state.target_suggestion = suggest_suffix(target).string();
  state.dialog = Dialog::TargetPolicy;
  state.dialog_choice = 0;
}

void apply_target_policy(AppState &state) {
  std::string error;
  if (state.dialog_choice == 0) {
    state.target.clear();
    state.page_message = "choose another folder";
    return;
  }
  const bool overwrite = state.dialog_choice == 1;
  const std::filesystem::path target = std::filesystem::u8path(
      overwrite ? state.target : state.target_suggestion);
  if (!state.generator.export_to(target, overwrite, error)) {
    state.page_message = error;
    return;
  }
  state.exported = true;
  state.save_label = "exit";
  state.page_message.clear();
  if (!overwrite)
    state.target = target.string();
}

bool handle_key(AppState &state, const Snapshot &snap, Event event) {
  if (state.dialog == Dialog::ConfirmEdit) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp ||
        event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = state.dialog_choice == 0 ? 1 : 0;
      return true;
    }
    if (event == Event::Return) {
      if (state.dialog_choice == 1)
        apply_pending_edit(state);
      else {
        state.dialog = Dialog::None;
        state.tab = state.page;
      }
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::TargetPolicy) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp) {
      state.dialog_choice = (state.dialog_choice + 2) % 3;
      return true;
    }
    if (event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = (state.dialog_choice + 1) % 3;
      return true;
    }
    if (event == Event::Return) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      apply_target_policy(state);
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::ConfirmCleanup) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    if (event == Event::ArrowLeft || event == Event::ArrowUp ||
        event == Event::ArrowRight || event == Event::ArrowDown) {
      state.dialog_choice = state.dialog_choice == 0 ? 1 : 0;
      return true;
    }
    if (event == Event::Return) {
      if (state.dialog_choice == 0)
        state.generator.remove_invalid();
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    return false;
  }
  if (state.dialog == Dialog::EditGroup) {
    if (event == Event::Escape) {
      state.dialog = Dialog::None;
      state.tab = state.page;
      return true;
    }
    return false;
  }

  if (event == Event::Escape) {
    if (state.delete_mode) {
      state.delete_mode = false;
      state.delete_sel.clear();
      return true;
    }
    if (state.popup_open) {
      state.popup_open = false;
      state.tab = state.page;
      return true;
    }
    if (state.page == 2) {
      state.page = 1;
      state.tab = 1;
      return true;
    }
    return false;
  }

  if (state.page == 2) {
    if (event == Event::Character('s')) {
      state.dialog = Dialog::ConfirmCleanup;
      state.dialog_choice = 0;
      return true;
    }
    return false;
  }

  if (state.page != 1)
    return false;

  if (state.popup_open)
    return false;

  if (event == Event::PageDown) {
    state.right_scroll += 10;
    return true;
  }
  if (event == Event::PageUp) {
    state.right_scroll -= 10;
    return true;
  }
  if (event == Event::Character('a')) {
    open_edit(state, snap, true);
    state.tab = 3;
    return true;
  }
  if (event == Event::Return) {
    if (state.delete_mode) {
      if (state.selected_id != 0) {
        if (state.delete_sel.count(state.selected_id) != 0)
          state.delete_sel.erase(state.selected_id);
        else
          state.delete_sel.insert(state.selected_id);
      }
      return true;
    }
    if (state.selected_id != 0) {
      open_edit(state, snap, false);
      state.tab = 3;
    }
    return true;
  }
  if (event == Event::Character('n')) {
    state.page = 2;
    state.tab = 2;
    return true;
  }
  if (event == Event::Character('K')) {
    state.generator.kill_all();
    return true;
  }
  if (event == Event::Character('k')) {
    state.generator.kill_group(state.selected_id);
    return true;
  }
  if (event == Event::Character('R')) {
    state.generator.rerun_all();
    return true;
  }
  if (event == Event::Character('r')) {
    state.generator.rerun_group(state.selected_id, false);
    return true;
  }
  if (event == Event::Character('d')) {
    state.generator.remove_group(state.selected_id);
    return true;
  }
  if (event == Event::ArrowUpCtrl) {
    if (state.selected_id != 0 &&
        state.generator.move_group(state.selected_id, -1)) {
      if (state.selected > 0)
        --state.selected;
    }
    return true;
  }
  if (event == Event::ArrowDownCtrl) {
    if (state.selected_id != 0 &&
        state.generator.move_group(state.selected_id, 1))
      ++state.selected;
    return true;
  }
  if (event == Event::ArrowUp) {
    if (state.selected > 0) {
      --state.selected;
      if (state.selected < static_cast<int>(snap.groups.size()))
        state.selected_id =
            snap.groups[static_cast<std::size_t>(state.selected)].id;
      return true;
    }
    return false;
  }
  if (event == Event::ArrowDown) {
    ++state.selected;
    if (state.selected < static_cast<int>(snap.groups.size()))
      state.selected_id =
          snap.groups[static_cast<std::size_t>(state.selected)].id;
    return true;
  }
  return false;
}

} // namespace datagen
} // namespace coding

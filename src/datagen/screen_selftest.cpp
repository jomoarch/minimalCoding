#include "screen_internal.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace coding {
namespace datagen {

void write_file(const std::filesystem::path &path, const char *text) {
  std::ofstream out(path, std::ios::binary);
  out << text;
}

int selftest() {
  const std::filesystem::path root =
      std::filesystem::current_path() / ".coding" / "cg_d_selftest";
  std::error_code ec;
  std::filesystem::remove_all(root, ec);
  std::filesystem::create_directories(root / "src", ec);

  write_file(root / "src" / "in.cpp",
             "#include <cstdio>\n"
             "#include <cstdlib>\n"
             "#include <cstring>\n"
             "int main(int argc, char** argv) {\n"
             "  unsigned long long seed = 0; int maxv = 100;\n"
             "  for (int i = 1; i < argc; ++i) {\n"
             "    if (!std::strcmp(argv[i], \"--seed\") && i + 1 < argc)\n"
             "      seed = std::strtoull(argv[++i], nullptr, 10);\n"
             "    else if (!std::strcmp(argv[i], \"--max\") && i + 1 < argc)\n"
             "      maxv = std::atoi(argv[++i]);\n"
             "  }\n"
             "  std::printf(\"%d %d %d\\n\", 3, (int)(seed % 1000), maxv);\n"
             "  return 0;\n"
             "}\n");
  write_file(root / "src" / "ans.cpp",
             "#include <cstdio>\n"
             "int main() {\n"
             "  int n = 0, a = 0, b = 0;\n"
             "  if (std::scanf(\"%d %d %d\", &n, &a, &b) != 3) return 1;\n"
             "  std::printf(\"%d\\n\", a + b);\n"
             "  return 0;\n"
             "}\n");

  Setup setup;
  setup.base = root;
  setup.coding_dir = root / ".coding";
  setup.args = {"g++", "-std=c++17"};
  setup.threads = 4;
  setup.prefix = "data";

  const std::filesystem::path tmp = root / "tmp";
  std::filesystem::create_directories(tmp, ec);
  _putenv_s("TMP", tmp.string().c_str());
  _putenv_s("TEMP", tmp.string().c_str());

  Generator generator;
  std::atomic<int> progress_calls{0};
  generator.set_progress_callback(
      [&] { progress_calls.fetch_add(1, std::memory_order_relaxed); });
  generator.set_setup(setup);
  generator.set_sources(root / "src" / "in.cpp", root / "src" / "ans.cpp");

  std::string error;
  if (!generator.build(error)) {
    std::printf("[selftest] build failed: %s\n", error.c_str());
    return 1;
  }
  const int id = generator.add_group(5, "--max 50", error);
  if (id == 0) {
    std::printf("[selftest] add_group failed: %s\n", error.c_str());
    return 1;
  }
  for (int i = 0; i < 600; ++i) {
    const Snapshot snap = generator.snapshot(id);
    if (snap.total != 0 && snap.done + snap.failed == snap.total)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const Snapshot snap = generator.snapshot(id);
  std::printf("[selftest] total=%zu done=%zu failed=%zu\n", snap.total,
              snap.done, snap.failed);
  const IntegratePlan plan = generator.integrate_plan();
  std::printf("[selftest] progress callbacks=%d\n", progress_calls.load());
  std::printf("[selftest] ready=%d width=%zu\n", plan.ready ? 1 : 0,
              plan.width);
  if (!generator.export_to(root / "out", true, error)) {
    std::printf("[selftest] export failed: %s\n", error.c_str());
    return 1;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root / "out"))
    std::printf("[selftest] %s\n", entry.path().filename().string().c_str());

  Generator input_only;
  input_only.set_setup(setup);
  input_only.set_sources(root / "src" / "in.cpp", {});
  std::string only_error;
  if (!input_only.build(only_error)) {
    std::printf("[selftest] input-only build failed: %s\n", only_error.c_str());
    return 1;
  }
  const int only_id = input_only.add_group(3, "--max 7", only_error);
  if (only_id == 0) {
    std::printf("[selftest] input-only add_group failed: %s\n",
                only_error.c_str());
    return 1;
  }
  for (int i = 0; i < 200; ++i) {
    const Snapshot s = input_only.snapshot(only_id);
    if (s.total != 0 && s.done + s.failed == s.total)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const Snapshot only_snap = input_only.snapshot(only_id);
  const IntegratePlan only_plan = input_only.integrate_plan();
  std::printf("[selftest] input-only answers=%d total=%zu done=%zu failed=%zu "
              "ready=%d\n",
              input_only.answers_enabled() ? 1 : 0, only_snap.total,
              only_snap.done, only_snap.failed, only_plan.ready ? 1 : 0);
  if (!input_only.export_to(root / "out_in", true, only_error)) {
    std::printf("[selftest] input-only export failed: %s\n",
                only_error.c_str());
    return 1;
  }
  for (const auto &entry : std::filesystem::directory_iterator(root / "out_in"))
    std::printf("[selftest] in-only: %s\n",
                entry.path().filename().string().c_str());

  const std::filesystem::path cached_in = root / "src" / "in.cpp";
  save_source_cache(setup, false, cached_in.string());
  save_source_cache(setup, true, (root / "src" / "missing.cpp").string());
  const std::string loaded_in = load_source_cache(setup, false);
  const std::string loaded_ans = load_source_cache(setup, true);
  std::printf(
      "[selftest] cache in=%d ans_empty=%d browse=%s\n",
      loaded_in == cached_in.string() ? 1 : 0, loaded_ans.empty() ? 1 : 0,
      browse_start(setup, cached_in.string()).filename().string().c_str());

  write_file(root / "src" / "bad.cpp", "int main() { return 3; }\n");
  Generator failing;
  failing.set_setup(setup);
  failing.set_sources(root / "src" / "bad.cpp", {});
  std::string bad_error;
  if (!failing.build(bad_error)) {
    std::printf("[selftest] bad build failed: %s\n", bad_error.c_str());
    return 1;
  }
  const int bad_id = failing.add_group(2, "", bad_error);
  if (bad_id == 0) {
    std::printf("[selftest] bad add_group failed: %s\n", bad_error.c_str());
    return 1;
  }
  for (int i = 0; i < 400; ++i) {
    const Snapshot s = failing.snapshot(bad_id);
    if (s.total != 0 && s.done + s.failed == s.total)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  const Snapshot bad_snap = failing.snapshot(bad_id);
  std::printf("[selftest] failing: failed=%zu last_error=%s\n", bad_snap.failed,
              bad_snap.last_error.c_str());

  return 0;
}

int render_page_preview(int render_page, int render_w, int render_h) {
  AppState fake;
  Snapshot snap;
  const char *names[] = {"small", "medium", "large"};
  for (int i = 0; i < 12; ++i) {
    GroupView g;
    g.id = i + 1;
    g.name = names[i % 3];
    g.count = 3;
    g.opts = "--max 10";
    g.done = 1;
    snap.groups.push_back(g);
  }
  fake.selected = 0;
  fake.selected_id = 1;
  for (int i = 0; i < 50; ++i) {
    Point p;
    p.seed = 918273645ULL + static_cast<unsigned>(i);
    p.status = static_cast<PointStatus>(i % 6);
    p.in_size = 12;
    p.ans_size = 5;
    snap.points.push_back(p);
  }
  snap.total = 56;
  snap.done = 9;
  fake.prefix = "data";

  Setup fake_setup;
  fake_setup.config_path = "C:/problem/config.toml";
  fake_setup.base = "C:/problem";
  fake_setup.threads = 8;
  fake.generator.set_setup(fake_setup);
  fake.input_src = "C:/problem/gen.cpp";
  fake.answer_src = "C:/problem/std.cpp";
  fake.target = "C:/problem/data";
  fake.setup_message = "compiling...";

  Views views;
  const auto noop = [](const std::string &) {};
  InputOption simple;
  simple.multiline = false;
  views.prefix_in = Input(&fake.prefix, simple);
  views.input_in = Input(&fake.input_src, simple);
  views.answer_in = Input(&fake.answer_src, simple);
  views.target_in = Input(&fake.target, simple);
  views.browse_input = flat_button("browse", [noop] {});
  views.browse_answer = flat_button("browse", [noop] {});
  views.browse_target = flat_button("browse", [noop] {});
  views.compile = Button("compile and continue", [] {});
  views.save = Button("save", [] {});
  views.edit_name = Input(&fake.field_name, simple);
  views.edit_count = Input(&fake.field_count, simple);
  views.edit_opts = Input(&fake.field_opts, simple);
  views.edit_ok = flat_button("ok", [] {});
  views.edit_cancel = flat_button("cancel", [] {});
  views.group_add = flat_button("+", [] {});
  views.group_remove = flat_button("-", [] {});
  views.group_cancel = flat_button("<", [] {});
  views.group_delete = flat_button(">", [] {});

  Element page = text("");
  if (render_page == 0)
    page = view_setup(fake, views);
  else if (render_page == 1)
    page = view_generate(fake, snap, render_w, render_h, views);
  else if (render_page == 6) {
    snap.last_error = "p7 input: exit 1";
    page = view_generate(fake, snap, render_w, render_h, views);
  } else if (render_page == 5) {
    fake.dragging = true;
    fake.drag_row = 2;
    fake.drag_target = 6;
    page = view_generate(fake, snap, render_w, render_h, views);
  } else if (render_page == 4) {
    fake.delete_mode = true;
    fake.delete_sel.insert(1);
    fake.delete_sel.insert(3);
    page = view_generate(fake, snap, render_w, render_h, views);
  } else if (render_page == 3) {
    views.popup_kill = flat_button("Kill this group", [] {});
    views.popup_rerun = flat_button("Rerun unfinished points", [] {});
    views.popup_rerun_all = flat_button("Rerun all points", [] {});
    page =
        dbox({view_generate(fake, snap, render_w, render_h, views),
              at_position(
                  vbox({text("actions") | bold, separator(),
                        views.popup_kill->Render(), views.popup_rerun->Render(),
                        views.popup_rerun_all->Render()}) |
                      borderLight | clear_under | bgcolor(Color::Black),
                  12, 3)});
  } else
    page = view_integrate(fake, snap, fake.generator.integrate_plan(), views);

  Screen screen =
      Screen::Create(Dimension::Fixed(render_w), Dimension::Fixed(render_h));
  Render(screen, page);
  const std::string dump = screen.ToString();
  int line = 0;
  std::string current;
  for (std::size_t i = 0; i <= dump.size(); ++i) {
    const bool end = i == dump.size() || dump[i] == '\n';
    if (end) {
      std::printf("%2d |%s\n", line, current.c_str());
      ++line;
      current.clear();
      continue;
    }
    current.push_back(dump[i]);
  }
  return 0;
  return 0;
}

} // namespace datagen
} // namespace coding

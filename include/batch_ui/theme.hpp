#ifndef BATCH_UI_THEME_HPP
#define BATCH_UI_THEME_HPP

// Color/text/style helpers shared by the batch views and the WA renderer.

#include "batch/kernel.hpp"
#include "batch/wa_view.hpp"
#include "ftxui/dom/elements.hpp"
#include "ftxui/screen/color.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>

namespace coding {
namespace batch_ui {

std::string human_size(std::uintmax_t bytes);
std::string format_ms(std::chrono::milliseconds value);

// Result colors. Only status labels/names are colored; ordinary text stays
// the terminal default.
ftxui::Color verdict_color(batch::Verdict verdict);
ftxui::Element verdict_text(std::string_view text, batch::Verdict verdict);

// WA span styling. Out/Ans are red/green; OutToken/AnsToken are reverse
// (background) highlights; Dim is GrayDark.
ftxui::Color wa_color(batch::wa::Style style);
ftxui::Color wa_background(batch::wa::Style style);
ftxui::Element wa_span(const batch::wa::Span &span);

// The left pane uses FTXUI's borderLight. This is a named helper so the
// border style is consistent and easy to replace.
ftxui::Element light_border(ftxui::Element element);

// Left-pane status strings.
std::string compile_status_text(const batch::CompileInfo &info, bool rebuilt);
std::string scan_status_text(const batch::ScanInfo &info);

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_THEME_HPP

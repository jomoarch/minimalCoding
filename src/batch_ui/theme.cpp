#include "batch_ui/theme.hpp"

#include <cstdio>
#include <string>

namespace coding {
namespace batch_ui {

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

std::string format_ms(std::chrono::milliseconds value) {
  if (value.count() < 1000)
    return std::to_string(value.count()) + " ms";
  char buffer[32]{};
  std::snprintf(buffer, sizeof(buffer), "%.1f s",
                static_cast<double>(value.count()) / 1000.0);
  return buffer;
}

ftxui::Color verdict_color(batch::Verdict verdict) {
  switch (verdict) {
  case batch::Verdict::Accepted:
    return ftxui::Color::Green;
  case batch::Verdict::WrongAnswer:
    return ftxui::Color::Red;
  case batch::Verdict::TimeLimitExceeded:
  case batch::Verdict::MemoryLimitExceeded:
    return ftxui::Color::Yellow;
  case batch::Verdict::RuntimeError:
    return ftxui::Color::Magenta;
  case batch::Verdict::SystemError:
    return ftxui::Color::Red;
  case batch::Verdict::Killed:
  case batch::Verdict::Skipped:
  case batch::Verdict::Unchecked:
  case batch::Verdict::Pending:
  case batch::Verdict::Running:
    return ftxui::Color::GrayDark;
  }
  return ftxui::Color::GrayDark;
}

ftxui::Element verdict_text(std::string_view text, batch::Verdict verdict) {
  return ftxui::text(std::string(text)) | ftxui::color(verdict_color(verdict));
}

ftxui::Color wa_color(batch::wa::Style style) {
  switch (style) {
  case batch::wa::Style::Out:
    return ftxui::Color::Red;
  case batch::wa::Style::Ans:
    return ftxui::Color::Green;
  case batch::wa::Style::Dim:
    return ftxui::Color::GrayDark;
  case batch::wa::Style::OutToken:
  case batch::wa::Style::AnsToken:
    return ftxui::Color::Black;
  case batch::wa::Style::Normal:
    break;
  }
  return ftxui::Color();
}

ftxui::Color wa_background(batch::wa::Style style) {
  switch (style) {
  case batch::wa::Style::OutToken:
    return ftxui::Color::Red;
  case batch::wa::Style::AnsToken:
    return ftxui::Color::Green;
  default:
    break;
  }
  return ftxui::Color();
}

ftxui::Element wa_span(const batch::wa::Span &span) {
  switch (span.style) {
  case batch::wa::Style::Normal:
    return ftxui::text(span.text);
  case batch::wa::Style::Dim:
    return ftxui::text(span.text) | ftxui::color(ftxui::Color::GrayDark);
  case batch::wa::Style::Out:
    return ftxui::text(span.text) | ftxui::color(ftxui::Color::Red);
  case batch::wa::Style::Ans:
    return ftxui::text(span.text) | ftxui::color(ftxui::Color::Green);
  case batch::wa::Style::OutToken:
    return ftxui::text(span.text) | ftxui::color(ftxui::Color::Black) |
           ftxui::bgcolor(ftxui::Color::Red);
  case batch::wa::Style::AnsToken:
    return ftxui::text(span.text) | ftxui::color(ftxui::Color::Black) |
           ftxui::bgcolor(ftxui::Color::Green);
  }
  return ftxui::text(span.text);
}

ftxui::Element light_border(ftxui::Element element) {
  return element | ftxui::borderLight;
}

std::string compile_status_text(const batch::CompileInfo &info, bool rebuilt) {
  if (!info.ok)
    return "compile failed";
  if (rebuilt)
    return "compiled " + format_ms(info.time) + " | " +
           human_size(info.exe_size);
  return "up-to-date | " + human_size(info.exe_size);
}

std::string scan_status_text(const batch::ScanInfo &info) {
  if (info.ok) {
    return std::to_string(info.cases) + " cases | " +
           std::to_string(info.without_expected) + " unchecked";
  }
  if (info.message.find("not found") != std::string::npos)
    return "folder not found";
  return "scan failed";
}

} // namespace batch_ui
} // namespace coding

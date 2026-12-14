#ifndef BATCH_UI_WA_RENDER_HPP
#define BATCH_UI_WA_RENDER_HPP

// Converts the UI-independent WA view model into FTXUI Elements.
// No diff computation, wrapping or scrolling happens here; that is already
// done by batch_wa (prepare/render).

#include "batch/wa_view.hpp"
#include "ftxui/dom/elements.hpp"

namespace coding {
namespace batch_ui {

ftxui::Element render_wa_span(const batch::wa::Span &span);
ftxui::Element render_wa_row(const batch::wa::Row &row,
                             const batch::wa::View &view);
ftxui::Element render_wa_view(const batch::wa::View &view);

} // namespace batch_ui
} // namespace coding

#endif // BATCH_UI_WA_RENDER_HPP

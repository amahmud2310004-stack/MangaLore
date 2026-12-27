#pragma once

#include <string>
#include <vector>

#include "image.hpp"

namespace koma {

/** Natural-sorted image entries inside a CBZ archive (skipping __MACOSX / hidden files). */
std::vector<std::string> inspect_cbz(const std::string& path);
ImageBGR extract_cbz_page(const std::string& path, const std::string& entry_name);

/** PDFium dynamic loader for native multi-page PDF manga rendering. */
bool init_pdfium(const std::string& dll_path);
int inspect_pdf(const std::string& path);
ImageBGR render_pdf_page(const std::string& path, int page_index);

bool natural_less(const std::string& a, const std::string& b);
std::string slugify_series(const std::string& title, const std::string& fallback);

}  // namespace koma

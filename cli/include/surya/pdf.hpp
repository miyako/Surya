// PDF rasterization with the operating system's renderer (CoreGraphics on
// macOS, Windows.Data.Pdf on Windows): nothing to license, bundle or sign.
#pragma once
#include <memory>
#include <string>

#include "surya/image.hpp"

namespace surya {

struct PdfRender {
    Image image;
    int rotation = 0;
    double dpi = 0;  // effective resolution, lowered when the page is very large
};

class PdfDocument {
public:
    virtual ~PdfDocument() = default;
    virtual int page_count() const = 0;
    virtual PdfRender render(int index, double dpi, const Limits& limits) = 0;
    static std::unique_ptr<PdfDocument> open(const Bytes& data, const std::string& password);
    static bool available();
};

struct PdfPixels {
    int width = 0, height = 0;
    double dpi = 0;
};
// Pixel size for a page in points, within the side limit.
PdfPixels pdf_pixels(double width_pt, double height_pt, double dpi, const Limits& limits);

}  // namespace surya

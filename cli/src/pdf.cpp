#include "surya/pdf.hpp"

#include <algorithm>
#include <cmath>

namespace surya {

PdfPixels pdf_pixels(double width_pt, double height_pt, double dpi, const Limits& limits) {
    if (!(width_pt > 0) || !(height_pt > 0) || !std::isfinite(width_pt) || !std::isfinite(height_pt))
        throw Error("source_unreadable", "The PDF page has no visible area");
    const double longest = std::max(width_pt, height_pt) * dpi / 72;
    if (longest > static_cast<double>(limits.image_side)) dpi *= static_cast<double>(limits.image_side) / longest;
    PdfPixels out;
    out.dpi = dpi;
    const auto side = [&](double points) {
        return static_cast<int>(std::clamp(std::ceil(points * dpi / 72 - 1e-6), 1.0, static_cast<double>(limits.image_side)));
    };
    out.width = side(width_pt);
    out.height = side(height_pt);
    check_image_size(out.width, out.height, limits);
    return out;
}

#if !defined(__APPLE__) && !defined(_WIN32)
bool PdfDocument::available() { return false; }
std::unique_ptr<PdfDocument> PdfDocument::open(const Bytes&, const std::string&) {
    throw Error("unsupported_input", "PDF input is supported on macOS and Windows only");
}
int platform_frame_count(const Bytes&) { return 1; }
DecodedImage platform_decode(const Bytes& data, int, const Limits&) {
    throw Error("unsupported_input", "This image format is supported on macOS and Windows only",
                {{"format", kind_name(sniff(data))}});
}
#endif

}  // namespace surya

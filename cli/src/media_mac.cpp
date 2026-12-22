// ImageIO decoding and CoreGraphics PDF rendering.
#if defined(__APPLE__)
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>

#include "surya/pdf.hpp"

namespace surya {
namespace {

template <typename T>
class Ref {
public:
    explicit Ref(T value = nullptr) : value_(value) {}
    ~Ref() { if (value_) CFRelease(value_); }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    T get() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }

private:
    T value_;
};

// White RGBX canvas; `draw` receives the context, pixels are returned packed.
template <typename Draw>
Image paint(int width, int height, Draw draw) {
    const std::size_t stride = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> pixels(stride * static_cast<std::size_t>(height), 255);
    Ref<CGColorSpaceRef> space(CGColorSpaceCreateWithName(kCGColorSpaceSRGB));
    Ref<CGContextRef> context(CGBitmapContextCreate(pixels.data(), static_cast<std::size_t>(width), static_cast<std::size_t>(height), 8, stride, space.get(),
                                                    static_cast<std::uint32_t>(kCGImageAlphaNoneSkipLast) | static_cast<std::uint32_t>(kCGBitmapByteOrder32Big)));
    if (!context) throw Error("internal", "A drawing surface could not be created");
    draw(context.get());
    CGContextFlush(context.get());
    Image image;
    image.width = width;
    image.height = height;
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    image.rgb.resize(count * 3);
    for (std::size_t i = 0; i < count; ++i)
        for (std::size_t c = 0; c < 3; ++c) image.rgb[i * 3 + c] = pixels[i * 4 + c];
    return image;
}

std::int64_t number(CFDictionaryRef dict, CFStringRef key, std::int64_t fallback) {
    const auto value = static_cast<CFNumberRef>(CFDictionaryGetValue(dict, key));
    std::int64_t out = fallback;
    if (value && CFGetTypeID(value) == CFNumberGetTypeID()) CFNumberGetValue(value, kCFNumberSInt64Type, &out);
    return out;
}

class MacPdf : public PdfDocument {
public:
    MacPdf(const Bytes& data, const std::string& password)
        : data_(CFDataCreate(nullptr, data.data(), static_cast<CFIndex>(data.size()))),
          provider_(CGDataProviderCreateWithCFData(data_.get())),
          document_(CGPDFDocumentCreateWithProvider(provider_.get())) {
        if (!document_) throw Error("source_unreadable", "The PDF cannot be opened");
        if (!CGPDFDocumentIsUnlocked(document_.get())) {
            if (password.empty())
                throw Error("source_unreadable", "The PDF is encrypted and needs a password", {{"reason", "password_required"}});
            if (!CGPDFDocumentUnlockWithPassword(document_.get(), password.c_str()))
                throw Error("source_unreadable", "The PDF password is not correct", {{"reason", "password_incorrect"}});
        }
    }
    int page_count() const override { return static_cast<int>(CGPDFDocumentGetNumberOfPages(document_.get())); }

    PdfRender render(int index, double dpi, const Limits& limits) override {
        const CGPDFPageRef page = CGPDFDocumentGetPage(document_.get(), static_cast<std::size_t>(index) + 1);
        if (!page) throw Error("source_unreadable", "The PDF page cannot be read", {{"page", index + 1}});
        const CGRect box = CGPDFPageGetBoxRect(page, kCGPDFCropBox);
        const int rotation = ((CGPDFPageGetRotationAngle(page) % 360) + 360) % 360;
        const double w = box.size.width, h = box.size.height;
        const bool swap = rotation == 90 || rotation == 270;
        const auto size = pdf_pixels(swap ? h : w, swap ? w : h, dpi, limits);
        PdfRender out;
        out.rotation = rotation;
        out.dpi = size.dpi;
        out.image = paint(size.width, size.height, [&](CGContextRef context) {
            CGContextSetInterpolationQuality(context, kCGInterpolationHigh);
            CGContextScaleCTM(context, size.width / (swap ? h : w), size.height / (swap ? w : h));
            const double x = box.origin.x, y = box.origin.y;
            CGAffineTransform turn = CGAffineTransformMake(1, 0, 0, 1, -x, -y);
            if (rotation == 90) turn = CGAffineTransformMake(0, -1, 1, 0, -y, w + x);
            else if (rotation == 180) turn = CGAffineTransformMake(-1, 0, 0, -1, w + x, h + y);
            else if (rotation == 270) turn = CGAffineTransformMake(0, 1, -1, 0, h + y, -x);
            CGContextConcatCTM(context, turn);
            CGContextClipToRect(context, box);
            CGContextDrawPDFPage(context, page);
        });
        return out;
    }

private:
    Ref<CFDataRef> data_;
    Ref<CGDataProviderRef> provider_;
    Ref<CGPDFDocumentRef> document_;
};

}  // namespace

bool PdfDocument::available() { return true; }
std::unique_ptr<PdfDocument> PdfDocument::open(const Bytes& data, const std::string& password) {
    return std::make_unique<MacPdf>(data, password);
}

int platform_frame_count(const Bytes& data) {
    Ref<CFDataRef> bytes(CFDataCreate(nullptr, data.data(), static_cast<CFIndex>(data.size())));
    Ref<CGImageSourceRef> source(CGImageSourceCreateWithData(bytes.get(), nullptr));
    const auto count = source ? CGImageSourceGetCount(source.get()) : 0;
    if (count == 0) throw Error("source_unreadable", "The image cannot be decoded");
    return static_cast<int>(count);
}

DecodedImage platform_decode(const Bytes& data, int frame, const Limits& limits) {
    Ref<CFDataRef> bytes(CFDataCreate(nullptr, data.data(), static_cast<CFIndex>(data.size())));
    Ref<CGImageSourceRef> source(CGImageSourceCreateWithData(bytes.get(), nullptr));
    if (!source) throw Error("source_unreadable", "The image cannot be decoded");
    const auto at = static_cast<std::size_t>(frame);
    Ref<CFDictionaryRef> properties(CGImageSourceCopyPropertiesAtIndex(source.get(), at, nullptr));
    if (!properties) throw Error("source_unreadable", "The image header cannot be decoded");
    check_image_size(number(properties.get(), kCGImagePropertyPixelWidth, 0),
                     number(properties.get(), kCGImagePropertyPixelHeight, 0), limits);
    Ref<CGImageRef> image(CGImageSourceCreateImageAtIndex(source.get(), at, nullptr));
    if (!image) throw Error("source_unreadable", "The image cannot be decoded");
    const int width = static_cast<int>(CGImageGetWidth(image.get())), height = static_cast<int>(CGImageGetHeight(image.get()));
    auto pixels = paint(width, height, [&](CGContextRef context) {
        CGContextSetInterpolationQuality(context, kCGInterpolationNone);
        CGContextDrawImage(context, CGRectMake(0, 0, width, height), image.get());
    });
    return apply_orientation(std::move(pixels), static_cast<int>(number(properties.get(), kCGImagePropertyOrientation, 1)));
}

}  // namespace surya
#endif

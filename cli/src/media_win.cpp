// WIC decoding and Windows.Data.Pdf rendering.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>

#include "surya/pdf.hpp"

#ifndef SURYA_NO_WINRT
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Storage.Streams.h>
#endif

namespace surya {
namespace {

template <typename T>
class Com {
public:
    Com() = default;
    ~Com() { if (value_) value_->Release(); }
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    T** put() { return &value_; }
    T* get() const { return value_; }
    T* operator->() const { return value_; }

private:
    T* value_ = nullptr;
};

// Keeps COM alive for the calling thread; a different existing mode is fine.
void ensure_com() {
    thread_local const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    (void)result;
}

void check(HRESULT result, const char* message) {
    if (FAILED(result)) throw Error("source_unreadable", message, {{"hresult", static_cast<std::int64_t>(static_cast<std::uint32_t>(result))}});
}

struct Decoder {
    Com<IWICImagingFactory> factory;
    Com<IWICStream> stream;
    Com<IWICBitmapDecoder> decoder;
    explicit Decoder(const Bytes& data) {
        ensure_com();
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put())),
              "The Windows imaging component is unavailable");
        check(factory->CreateStream(stream.put()), "The image cannot be read");
        check(stream->InitializeFromMemory(const_cast<BYTE*>(data.data()), static_cast<DWORD>(data.size())), "The image cannot be read");
        check(factory->CreateDecoderFromStream(stream.get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.put()),
              "The image cannot be decoded");
    }
};

int orientation(IWICBitmapFrameDecode* frame) {
    Com<IWICMetadataQueryReader> reader;
    if (FAILED(frame->GetMetadataQueryReader(reader.put()))) return 1;
    int value = 1;
    for (const wchar_t* query : {L"/ifd/{ushort=274}", L"/app1/ifd/{ushort=274}"}) {
        PROPVARIANT variant;
        PropVariantInit(&variant);
        if (SUCCEEDED(reader->GetMetadataByName(query, &variant)) && variant.vt == VT_UI2) value = variant.uiVal;
        PropVariantClear(&variant);
        if (value != 1) break;
    }
    return value;
}

}  // namespace

int platform_frame_count(const Bytes& data) {
    Decoder decoder(data);
    UINT count = 0;
    check(decoder.decoder->GetFrameCount(&count), "The image cannot be decoded");
    if (count == 0) throw Error("source_unreadable", "The image has no frames");
    return static_cast<int>(count);
}

DecodedImage platform_decode(const Bytes& data, int index, const Limits& limits) {
    Decoder decoder(data);
    Com<IWICBitmapFrameDecode> frame;
    check(decoder.decoder->GetFrame(static_cast<UINT>(index), frame.put()), "The image frame cannot be decoded");
    UINT width = 0, height = 0;
    check(frame->GetSize(&width, &height), "The image header cannot be decoded");
    check_image_size(width, height, limits);
    Com<IWICFormatConverter> converter;
    check(decoder.factory->CreateFormatConverter(converter.put()), "The image cannot be converted");
    check(converter->Initialize(frame.get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom), "The image pixel format is not supported");
    const std::size_t count = static_cast<std::size_t>(width) * height;
    std::vector<std::uint8_t> pixels(count * 4);
    // CopyPixels takes a 32-bit size: copy in bands.
    const UINT stride = width * 4, band = std::max(1u, 0x10000000u / stride);
    for (UINT y = 0; y < height; y += band) {
        const UINT rows = std::min(band, height - y);
        const WICRect area = {0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rows)};
        check(converter->CopyPixels(&area, stride, stride * rows, pixels.data() + static_cast<std::size_t>(y) * stride), "The image cannot be decoded");
    }
    Image image;
    image.width = static_cast<int>(width);
    image.height = static_cast<int>(height);
    image.rgb.resize(count * 3);
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned alpha = pixels[i * 4 + 3];
        for (std::size_t c = 0; c < 3; ++c)
            image.rgb[i * 3 + c] = static_cast<std::uint8_t>((pixels[i * 4 + c] * alpha + 255 * (255 - alpha) + 127) / 255);
    }
    return apply_orientation(std::move(image), orientation(frame.get()));
}

#ifdef SURYA_NO_WINRT
bool PdfDocument::available() { return false; }
std::unique_ptr<PdfDocument> PdfDocument::open(const Bytes&, const std::string&) {
    throw Error("unsupported_input", "This build has no PDF support");
}
#else
namespace {

namespace pdf = winrt::Windows::Data::Pdf;
namespace streams = winrt::Windows::Storage::Streams;

template <typename Work>
auto guarded(const char* message, Work work) -> decltype(work()) {
    try {
        return work();
    } catch (const winrt::hresult_error& e) {
        throw Error("source_unreadable", message,
                    {{"hresult", static_cast<std::int64_t>(static_cast<std::uint32_t>(e.code().value))}});
    }
}

class WinPdf : public PdfDocument {
public:
    WinPdf(const Bytes& data, const std::string& password) {
        ensure_com();
        guarded("The PDF cannot be opened", [&] {
            streams::DataWriter writer(stream_);
            writer.WriteBytes(winrt::array_view<const std::uint8_t>(data.data(), data.data() + data.size()));
            writer.StoreAsync().get();
            writer.FlushAsync().get();
            writer.DetachStream();
            stream_.Seek(0);
        });
        try {
            document_ = password.empty() ? pdf::PdfDocument::LoadFromStreamAsync(stream_).get()
                                         : pdf::PdfDocument::LoadFromStreamAsync(stream_, winrt::to_hstring(password)).get();
        } catch (const winrt::hresult_error& e) {
            if (e.code() == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD)) {
                if (password.empty())
                    throw Error("source_unreadable", "The PDF is encrypted and needs a password", {{"reason", "password_required"}});
                throw Error("source_unreadable", "The PDF password is not correct", {{"reason", "password_incorrect"}});
            }
            throw Error("source_unreadable", "The PDF cannot be opened",
                        {{"hresult", static_cast<std::int64_t>(static_cast<std::uint32_t>(e.code().value))}});
        }
    }
    int page_count() const override { return static_cast<int>(document_.PageCount()); }

    PdfRender render(int index, double dpi, const Limits& limits) override {
        ensure_com();
        PdfRender out;
        const Bytes png = guarded("The PDF page cannot be rendered", [&] {
            const auto page = document_.GetPage(static_cast<std::uint32_t>(index));
            const auto size = page.Size();  // device-independent pixels, 1/96 inch, already rotated
            const auto target = pdf_pixels(size.Width * 0.75, size.Height * 0.75, dpi, limits);
            out.dpi = target.dpi;
            out.rotation = static_cast<int>(page.Rotation()) * 90;
            pdf::PdfPageRenderOptions options;
            options.DestinationWidth(static_cast<std::uint32_t>(target.width));
            options.DestinationHeight(static_cast<std::uint32_t>(target.height));
            streams::InMemoryRandomAccessStream image;
            page.RenderToStreamAsync(image, options).get();
            const auto length = static_cast<std::uint32_t>(image.Size());
            streams::DataReader reader(image.GetInputStreamAt(0));
            reader.LoadAsync(length).get();
            Bytes bytes(length);
            reader.ReadBytes(winrt::array_view<std::uint8_t>(bytes.data(), bytes.data() + bytes.size()));
            return bytes;
        });
        // The display scale of the machine must not change the pixel size.
        out.image = decode_image(png, sniff(png), 0, limits).image;
        return out;
    }

private:
    streams::InMemoryRandomAccessStream stream_;
    pdf::PdfDocument document_{nullptr};
};

}  // namespace

bool PdfDocument::available() { return true; }
std::unique_ptr<PdfDocument> PdfDocument::open(const Bytes& data, const std::string& password) {
    return std::make_unique<WinPdf>(data, password);
}
#endif

}  // namespace surya
#endif

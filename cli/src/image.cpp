#include "surya/image.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_FAILURE_USERMSG
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb/stb_image.h>
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace surya {
namespace {

int jpeg_orientation(const Bytes& d) {
    std::size_t i = 2;
    while (i + 4 <= d.size() && d[i] == 0xFF) {
        const int marker = d[i + 1];
        if (marker == 0xDA || marker == 0xD9) break;
        const std::size_t length = static_cast<std::size_t>(d[i + 2] << 8 | d[i + 3]);
        if (length < 2 || i + 2 + length > d.size()) break;
        const std::size_t p = i + 4, size = length - 2;
        if (marker == 0xE1 && size >= 14 && std::memcmp(&d[p], "Exif\0\0", 6) == 0) {
            const std::uint8_t* t = &d[p + 6];
            const std::size_t n = size - 6;
            const bool little = t[0] == 'I';
            const auto u16 = [&](std::size_t o) -> unsigned { return little ? t[o] | t[o + 1] << 8 : t[o] << 8 | t[o + 1]; };
            const auto u32 = [&](std::size_t o) -> std::size_t {
                return little ? u16(o) | static_cast<std::size_t>(u16(o + 2)) << 16
                              : static_cast<std::size_t>(u16(o)) << 16 | u16(o + 2);
            };
            const std::size_t ifd = u32(4);
            if (ifd > n || n - ifd < 2) return 1;
            const unsigned count = u16(ifd);
            for (unsigned k = 0; k < count && ifd + 2 + (k + 1) * 12 <= n; ++k) {
                const std::size_t entry = ifd + 2 + k * 12;
                if (u16(entry) == 0x0112) {
                    const unsigned value = u16(entry + 8);
                    return value >= 1 && value <= 8 ? static_cast<int>(value) : 1;
                }
            }
            return 1;
        }
        i += 2 + length;
    }
    return 1;
}

double lanczos3(double x) {
    if (x <= -3.0 || x >= 3.0) return 0.0;
    if (x == 0.0) return 1.0;
    constexpr double pi = 3.14159265358979323846;
    const double a = x * pi, b = a / 3.0;
    return std::sin(a) / a * (std::sin(b) / b);
}

struct Kernel {
    int size = 0;
    std::vector<int> starts, counts;
    std::vector<std::int32_t> weights;
};

// Pillow's fixed-point resampling coefficients, so results match the reference.
constexpr int kPrecision = 32 - 8 - 2;

Kernel make_kernel(int in, int out) {
    const double scale = static_cast<double>(in) / out;
    const double filter_scale = std::max(scale, 1.0);
    const double support = 3.0 * filter_scale;
    Kernel kernel;
    kernel.size = static_cast<int>(std::ceil(support)) * 2 + 1;
    kernel.starts.resize(static_cast<std::size_t>(out));
    kernel.counts.resize(static_cast<std::size_t>(out));
    kernel.weights.assign(static_cast<std::size_t>(out) * static_cast<std::size_t>(kernel.size), 0);
    std::vector<double> row(static_cast<std::size_t>(kernel.size));
    for (int x = 0; x < out; ++x) {
        const double center = (x + 0.5) * scale;
        const int first = std::max(0, static_cast<int>(center - support + 0.5));
        const int count = std::min(in, static_cast<int>(center + support + 0.5)) - first;
        double total = 0;
        for (int k = 0; k < count; ++k) {
            row[static_cast<std::size_t>(k)] = lanczos3((k + first - center + 0.5) / filter_scale);
            total += row[static_cast<std::size_t>(k)];
        }
        for (int k = 0; k < count; ++k) {
            const double w = row[static_cast<std::size_t>(k)] / (total != 0 ? total : 1) * (1 << kPrecision);
            kernel.weights[static_cast<std::size_t>(x) * static_cast<std::size_t>(kernel.size) + static_cast<std::size_t>(k)] =
                static_cast<std::int32_t>(w < 0 ? w - 0.5 : w + 0.5);
        }
        kernel.starts[static_cast<std::size_t>(x)] = first;
        kernel.counts[static_cast<std::size_t>(x)] = count;
    }
    return kernel;
}

std::uint8_t clip8(std::int32_t value) {
    value >>= kPrecision;
    return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

std::array<double, 3> channel_deviation(const Image& image) {
    std::array<double, 3> sum{}, square{};
    for (std::size_t i = 0; i < image.rgb.size(); ++i) {
        const double v = image.rgb[i];
        sum[i % 3] += v;
        square[i % 3] += v * v;
    }
    const double n = static_cast<double>(image.rgb.size() / 3);
    std::array<double, 3> out{};
    for (std::size_t c = 0; c < 3; ++c) out[c] = std::sqrt(std::max(0.0, square[c] / n - sum[c] / n * (sum[c] / n)));
    return out;
}

}  // namespace

FileKind sniff(const Bytes& d) {
    const auto starts = [&](const char* magic, std::size_t n, std::size_t at = 0) {
        return d.size() >= at + n && std::memcmp(d.data() + at, magic, n) == 0;
    };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return FileKind::Png;
    if (starts("\xFF\xD8\xFF", 3)) return FileKind::Jpeg;
    if (starts("II*\0", 4) || starts("MM\0*", 4)) return FileKind::Tiff;
    if (starts("RIFF", 4) && starts("WEBP", 4, 8)) return FileKind::Webp;
    if (starts("BM", 2)) return FileKind::Bmp;
    // Real-world PDFs may carry leading bytes before the header.
    const std::size_t limit = std::min<std::size_t>(d.size(), 1024);
    static const char pdf[] = "%PDF-";
    if (std::search(d.begin(), d.begin() + static_cast<long>(limit), pdf, pdf + 5) != d.begin() + static_cast<long>(limit))
        return FileKind::Pdf;
    return FileKind::Unknown;
}

const char* kind_name(FileKind kind) {
    switch (kind) {
        case FileKind::Png: return "png";
        case FileKind::Jpeg: return "jpeg";
        case FileKind::Tiff: return "tiff";
        case FileKind::Webp: return "webp";
        case FileKind::Bmp: return "bmp";
        case FileKind::Pdf: return "pdf";
        case FileKind::Unknown: break;
    }
    return "unknown";
}

void check_image_size(std::int64_t width, std::int64_t height, const Limits& limits) {
    if (width <= 0 || height <= 0) throw Error("source_unreadable", "The image has no pixels");
    if (width > limits.image_side || height > limits.image_side)
        throw Error("source_too_large", "The image is wider or taller than the configured limit",
                    {{"width", width}, {"height", height}, {"limit", limits.image_side}});
    if (width * height * 3 > limits.image_bytes)
        throw Error("source_too_large", "The decoded image exceeds the configured memory limit",
                    {{"bytes", width * height * 3}, {"limit", limits.image_bytes}});
}

DecodedImage apply_orientation(Image in, int orientation) {
    static const int rotations[] = {0, 0, 0, 180, 180, 90, 90, 270, 270};
    DecodedImage out;
    if (orientation < 2 || orientation > 8) {
        out.image = std::move(in);
        return out;
    }
    out.rotation = rotations[orientation];
    const bool swap = orientation >= 5;
    const int w = in.width, h = in.height;
    out.image.width = swap ? h : w;
    out.image.height = swap ? w : h;
    out.image.rgb.resize(in.rgb.size());
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int dx = x, dy = y;
            switch (orientation) {
                case 2: dx = w - 1 - x; break;
                case 3: dx = w - 1 - x; dy = h - 1 - y; break;
                case 4: dy = h - 1 - y; break;
                case 5: dx = y; dy = x; break;
                case 6: dx = h - 1 - y; dy = x; break;
                case 7: dx = h - 1 - y; dy = w - 1 - x; break;
                case 8: dx = y; dy = w - 1 - x; break;
                default: break;
            }
            std::memcpy(&out.image.rgb[(static_cast<std::size_t>(dy) * static_cast<std::size_t>(out.image.width) + static_cast<std::size_t>(dx)) * 3],
                        &in.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3], 3);
        }
    }
    return out;
}

int image_frame_count(const Bytes& data, FileKind kind) {
    return kind == FileKind::Tiff ? platform_frame_count(data) : 1;
}

DecodedImage decode_image(const Bytes& data, FileKind kind, int frame, const Limits& limits) {
    if (kind == FileKind::Tiff || kind == FileKind::Webp) return platform_decode(data, frame, limits);
    int width = 0, height = 0, channels = 0;
    const int length = static_cast<int>(std::min<std::size_t>(data.size(), 0x7FFFFFFF));
    if (!stbi_info_from_memory(data.data(), length, &width, &height, &channels))
        throw Error("source_unreadable", "The image header cannot be decoded", {{"reason", stbi_failure_reason()}});
    check_image_size(width, height, limits);
    std::unique_ptr<stbi_uc, void (*)(void*)> pixels(
        stbi_load_from_memory(data.data(), length, &width, &height, &channels, 4), stbi_image_free);
    if (!pixels) throw Error("source_unreadable", "The image cannot be decoded", {{"reason", stbi_failure_reason()}});
    Image image;
    image.width = width;
    image.height = height;
    const std::size_t count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    image.rgb.resize(count * 3);
    for (std::size_t i = 0; i < count; ++i) {
        const unsigned alpha = pixels.get()[i * 4 + 3];
        for (std::size_t c = 0; c < 3; ++c)  // transparent pixels show white paper
            image.rgb[i * 3 + c] = static_cast<std::uint8_t>((pixels.get()[i * 4 + c] * alpha + 255 * (255 - alpha) + 127) / 255);
    }
    return apply_orientation(std::move(image), kind == FileKind::Jpeg ? jpeg_orientation(data) : 1);
}

void surya_size(int width, int height, int& out_width, int& out_height) {
    constexpr double grid = 28;
    constexpr double max_pixels = 3072.0 * 2048.0, min_pixels = 1792.0 * 28.0;
    const double pixels = static_cast<double>(width) * height;
    const double aspect = static_cast<double>(width) / height;
    double scale = 1.0;
    if (pixels > max_pixels) scale = std::sqrt(max_pixels / pixels);
    else if (pixels < min_pixels) scale = std::sqrt(min_pixels / pixels);
    // nearbyint rounds half to even, like Python's round().
    int w = std::max(1, static_cast<int>(std::nearbyint(width * scale / grid)));
    int h = std::max(1, static_cast<int>(std::nearbyint(height * scale / grid)));
    while (static_cast<double>(w) * h * grid * grid > max_pixels) {
        if (w == 1 && h == 1) break;
        if (w == 1) { --h; continue; }
        if (h == 1) { --w; continue; }
        const double w_loss = std::abs(static_cast<double>(w - 1) / h - aspect);
        const double h_loss = std::abs(static_cast<double>(w) / (h - 1) - aspect);
        if (w_loss < h_loss) --w;
        else --h;
    }
    out_width = w * 28;
    out_height = h * 28;
}

Image resize_lanczos(const Image& in, int width, int height) {
    if (in.width == width && in.height == height) return in;
    Image middle, out;
    const Image* source = &in;
    if (width != in.width) {
        const auto kernel = make_kernel(in.width, width);
        middle.width = width;
        middle.height = in.height;
        middle.rgb.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(in.height) * 3);
        for (int y = 0; y < in.height; ++y) {
            const std::uint8_t* row = &in.rgb[static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) * 3];
            std::uint8_t* target = &middle.rgb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 3];
            for (int x = 0; x < width; ++x) {
                const auto* weights = &kernel.weights[static_cast<std::size_t>(x) * static_cast<std::size_t>(kernel.size)];
                const std::uint8_t* p = row + kernel.starts[static_cast<std::size_t>(x)] * 3;
                std::int32_t r = 1 << (kPrecision - 1), g = r, b = r;
                for (int k = 0; k < kernel.counts[static_cast<std::size_t>(x)]; ++k, p += 3) {
                    r += p[0] * weights[k];
                    g += p[1] * weights[k];
                    b += p[2] * weights[k];
                }
                *target++ = clip8(r);
                *target++ = clip8(g);
                *target++ = clip8(b);
            }
        }
        source = &middle;
    }
    if (height == in.height) return middle;
    const auto kernel = make_kernel(in.height, height);
    const std::size_t stride = static_cast<std::size_t>(width) * 3;
    out.width = width;
    out.height = height;
    out.rgb.resize(stride * static_cast<std::size_t>(height));
    std::vector<std::int32_t> line(stride);
    for (int y = 0; y < height; ++y) {
        std::fill(line.begin(), line.end(), 1 << (kPrecision - 1));
        const auto* weights = &kernel.weights[static_cast<std::size_t>(y) * static_cast<std::size_t>(kernel.size)];
        for (int k = 0; k < kernel.counts[static_cast<std::size_t>(y)]; ++k) {
            const std::uint8_t* p = &source->rgb[static_cast<std::size_t>(kernel.starts[static_cast<std::size_t>(y)] + k) * stride];
            const std::int32_t weight = weights[k];
            for (std::size_t x = 0; x < stride; ++x) line[x] += p[x] * weight;
        }
        std::uint8_t* target = &out.rgb[static_cast<std::size_t>(y) * stride];
        for (std::size_t x = 0; x < stride; ++x) target[x] = clip8(line[x]);
    }
    return out;
}

Image scale_to_fit(const Image& image) {
    int width = 0, height = 0;
    surya_size(image.width, image.height, width, height);
    return resize_lanczos(image, width, height);
}

Image crop(const Image& in, int x0, int y0, int x1, int y1) {
    x0 = std::clamp(x0, 0, in.width);
    y0 = std::clamp(y0, 0, in.height);
    x1 = std::clamp(x1, 0, in.width);
    y1 = std::clamp(y1, 0, in.height);
    if (x1 <= x0 || y1 <= y0) { x0 = y0 = 0; x1 = y1 = 1; }  // degenerate box, as upstream
    Image out;
    out.width = x1 - x0;
    out.height = y1 - y0;
    out.rgb.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 3);
    for (int y = 0; y < out.height; ++y)
        std::memcpy(&out.rgb[static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) * 3],
                    &in.rgb[(static_cast<std::size_t>(y + y0) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x0)) * 3],
                    static_cast<std::size_t>(out.width) * 3);
    return out;
}

bool is_blank(const Image& image) {
    if (image.rgb.empty()) return false;
    std::size_t white = 0;
    const std::size_t count = image.rgb.size() / 3;
    for (std::size_t i = 0; i < count; ++i) {
        const auto* p = &image.rgb[i * 3];
        white += p[0] >= 245 && p[1] >= 245 && p[2] >= 245;
    }
    if (static_cast<double>(white) / static_cast<double>(count) > 0.99) return true;
    const auto deviation = channel_deviation(image);
    return *std::max_element(deviation.begin(), deviation.end()) < 8.0;
}

bool is_uniform(const Image& image) {
    std::array<std::uint8_t, 3> low{255, 255, 255}, high{0, 0, 0};
    for (std::size_t i = 0; i < image.rgb.size(); ++i) {
        low[i % 3] = std::min(low[i % 3], image.rgb[i]);
        high[i % 3] = std::max(high[i % 3], image.rgb[i]);
    }
    for (std::size_t c = 0; c < 3; ++c)
        if (high[c] > low[c] && high[c] - low[c] > 8) return false;
    return true;
}

namespace {

struct BitWriter {
    Bytes& out;
    std::uint32_t buffer = 0;
    int bits = 0;
    void put(std::uint32_t value, int count) {
        buffer |= value << bits;
        bits += count;
        while (bits >= 8) { out.push_back(static_cast<std::uint8_t>(buffer)); buffer >>= 8; bits -= 8; }
    }
    void huffman(std::uint32_t code, int count) {
        std::uint32_t reversed = 0;
        for (int i = 0; i < count; ++i) reversed |= (code >> i & 1) << (count - 1 - i);
        put(reversed, count);
    }
    void symbol(int s) {
        if (s < 144) huffman(static_cast<std::uint32_t>(0x30 + s), 8);
        else if (s < 256) huffman(static_cast<std::uint32_t>(0x190 + s - 144), 9);
        else if (s < 280) huffman(static_cast<std::uint32_t>(s - 256), 7);
        else huffman(static_cast<std::uint32_t>(0xC0 + s - 280), 8);
    }
    void flush() { if (bits > 0) { out.push_back(static_cast<std::uint8_t>(buffer)); buffer = 0; bits = 0; } }
};

// One fixed-Huffman deflate block with greedy LZ77. Pages are mostly white
// paper, so this is close to zlib level 1 without another dependency.
Bytes zlib_compress(const Bytes& data) {
    static const int length_base[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int length_bits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int distance_base[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int distance_bits[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    Bytes out = {0x78, 0x01};
    BitWriter writer{out};
    writer.put(1, 1);
    writer.put(1, 2);
    std::vector<std::int64_t> last(1 << 15, -1);
    const std::size_t n = data.size();
    const auto hash = [&](std::size_t i) {
        return ((data[i] | static_cast<std::uint32_t>(data[i + 1]) << 8 | static_cast<std::uint32_t>(data[i + 2]) << 16) * 2654435761u) >> 17;
    };
    for (std::size_t i = 0; i < n;) {
        std::size_t match = 0, distance = 0;
        if (i + 3 <= n) {
            const auto key = hash(i);
            const auto previous = last[key];
            last[key] = static_cast<std::int64_t>(i);
            if (previous >= 0 && i - static_cast<std::size_t>(previous) <= 32768) {
                const std::size_t from = static_cast<std::size_t>(previous), limit = std::min<std::size_t>(258, n - i);
                while (match < limit && data[from + match] == data[i + match]) ++match;
                distance = i - from;
            }
        }
        if (match < 3) { writer.symbol(data[i++]); continue; }
        int code = 28;
        while (length_base[code] > static_cast<int>(match)) --code;
        writer.symbol(257 + code);
        writer.put(static_cast<std::uint32_t>(static_cast<int>(match) - length_base[code]), length_bits[code]);
        code = 29;
        while (distance_base[code] > static_cast<int>(distance)) --code;
        writer.huffman(static_cast<std::uint32_t>(code), 5);
        writer.put(static_cast<std::uint32_t>(static_cast<int>(distance) - distance_base[code]), distance_bits[code]);
        i += match;
    }
    writer.symbol(256);
    writer.flush();
    std::uint32_t a = 1, b = 0;
    for (std::size_t i = 0; i < n;) {
        for (const std::size_t stop = std::min(n, i + 5552); i < stop; ++i) { a += data[i]; b += a; }
        a %= 65521;
        b %= 65521;
    }
    for (int shift : {24, 16, 8, 0}) out.push_back(static_cast<std::uint8_t>((b << 16 | a) >> shift));
    return out;
}

std::uint32_t crc32(const std::uint8_t* data, std::size_t size) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ crc >> 8;
    return ~crc;
}

void big_endian(Bytes& out, std::uint32_t value) {
    for (int shift : {24, 16, 8, 0}) out.push_back(static_cast<std::uint8_t>(value >> shift));
}

void chunk(Bytes& out, const char* type, const Bytes& body) {
    big_endian(out, static_cast<std::uint32_t>(body.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), body.begin(), body.end());
    big_endian(out, crc32(&out[start], out.size() - start));
}

}  // namespace

Bytes encode_png(const Image& image) {
    const std::size_t stride = static_cast<std::size_t>(image.width) * 3;
    Bytes raw;
    raw.reserve((stride + 1) * static_cast<std::size_t>(image.height));
    for (int y = 0; y < image.height; ++y) {
        const std::uint8_t* row = &image.rgb[static_cast<std::size_t>(y) * stride];
        raw.push_back(y ? 2 : 0);  // "Up" filter
        for (std::size_t x = 0; x < stride; ++x)
            raw.push_back(static_cast<std::uint8_t>(y ? row[x] - *(row + x - stride) : row[x]));
    }
    Bytes out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    Bytes header;
    big_endian(header, static_cast<std::uint32_t>(image.width));
    big_endian(header, static_cast<std::uint32_t>(image.height));
    header.insert(header.end(), {8, 2, 0, 0, 0});
    chunk(out, "IHDR", header);
    chunk(out, "IDAT", zlib_compress(raw));
    chunk(out, "IEND", {});
    return out;
}

std::string base64(const Bytes& data) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::size_t left = data.size() - i;
        const std::uint32_t v = static_cast<std::uint32_t>(data[i]) << 16 |
                                (left > 1 ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0) | (left > 2 ? data[i + 2] : 0);
        out += digits[v >> 18];
        out += digits[v >> 12 & 63];
        out += left > 1 ? digits[v >> 6 & 63] : '=';
        out += left > 2 ? digits[v & 63] : '=';
    }
    return out;
}

}  // namespace surya

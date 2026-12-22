// Decoding, geometry and pixel statistics.
#pragma once
#include <string>
#include <vector>

#include "surya/types.hpp"

namespace surya {

using Bytes = std::vector<std::uint8_t>;

enum class FileKind { Png, Jpeg, Tiff, Webp, Bmp, Pdf, Unknown };
FileKind sniff(const Bytes& data);
const char* kind_name(FileKind kind);

struct DecodedImage {
    Image image;
    int rotation = 0;  // degrees clockwise applied to make the page upright
};

int image_frame_count(const Bytes& data, FileKind kind);
DecodedImage decode_image(const Bytes& data, FileKind kind, int frame, const Limits& limits);
void check_image_size(std::int64_t width, std::int64_t height, const Limits& limits);
DecodedImage apply_orientation(Image image, int exif_orientation);

// OS codecs (ImageIO / WIC) for formats stb_image does not read.
int platform_frame_count(const Bytes& data);
DecodedImage platform_decode(const Bytes& data, int frame, const Limits& limits);

// Target size used by Surya: at most 3072*2048 pixels, multiples of 28.
void surya_size(int width, int height, int& out_width, int& out_height);
Image resize_lanczos(const Image& image, int width, int height);
Image scale_to_fit(const Image& image);
Image crop(const Image& image, int x0, int y0, int x1, int y1);

bool is_blank(const Image& image);          // upstream heuristic: near-white or near-uniform
bool is_uniform(const Image& image);        // no visible content at all
Bytes encode_png(const Image& image);
std::string base64(const Bytes& data);

}  // namespace surya

// NativeXRenderer - see texture_images.h.

#include "texture_images.h"

#include <native_x_renderer/native_x_renderer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>

// The image decoders of stb_image (the SDK's thirdparty), private to this file: PNG, JPEG, BMP and TGA.
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#include "stb_image.h"

namespace native_x_renderer {

using namespace Diligent;

namespace {

constexpr uint32_t kMostTexels = 16384;  // a side

// The next level, each texel the average of the 2x2 (or 2x1, 1x2) texels it covers.
void HalfLevel(const uint8_t* src, uint32_t w, uint32_t h, uint8_t* dst, uint32_t nw, uint32_t nh) {
  for (uint32_t y = 0; y < nh; ++y) {
    const uint32_t y0 = std::min(h - 1, y * 2), y1 = std::min(h - 1, y * 2 + 1);
    for (uint32_t x = 0; x < nw; ++x) {
      const uint32_t x0 = std::min(w - 1, x * 2), x1 = std::min(w - 1, x * 2 + 1);
      for (uint32_t c = 0; c < 4; ++c) {
        const uint32_t sum = src[(size_t(y0) * w + x0) * 4 + c] + src[(size_t(y0) * w + x1) * 4 + c] +
                             src[(size_t(y1) * w + x0) * 4 + c] + src[(size_t(y1) * w + x1) * 4 + c];
        dst[(size_t(y) * nw + x) * 4 + c] = uint8_t((sum + 2) / 4);
      }
    }
  }
}

uint64_t RgbaBytes(uint32_t w, uint32_t h, bool mips) {
  uint64_t bytes = uint64_t(w) * h * 4;
  while (mips && (w > 1 || h > 1)) {
    w = std::max(1u, w / 2);
    h = std::max(1u, h / 2);
    bytes += uint64_t(w) * h * 4;
  }
  return bytes;
}

// The mips of an RGBA8 image that has its base level only.
void MakeMips(TextureImage& image) {
  uint32_t w = image.width, h = image.height;
  image.data.resize(size_t(RgbaBytes(w, h, true)));
  image.levels = {{0, w * 4}};
  size_t from = 0;
  while (w > 1 || h > 1) {
    const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    const size_t to = from + size_t(w) * h * 4;
    HalfLevel(&image.data[from], w, h, &image.data[to], nw, nh);
    image.levels.push_back({to, nw * 4});
    w = nw;
    h = nh;
    from = to;
  }
}

uint32_t LE32(const std::vector<uint8_t>& b, size_t at) {
  return uint32_t(b[at]) | uint32_t(b[at + 1]) << 8 | uint32_t(b[at + 2]) << 16 | uint32_t(b[at + 3]) << 24;
}

bool IsDds(const std::vector<uint8_t>& file) { return file.size() >= 4 && !std::memcmp(file.data(), "DDS ", 4); }

// A DDS file's header.
struct Dds {
  uint32_t width = 0, height = 0, levels = 1;
  TEXTURE_FORMAT format = TEX_FORMAT_UNKNOWN;
  uint32_t block_bytes = 0;  // 0: 32-bit texels
  uint32_t channels = 4;
  bool swap_red_blue = false, opaque = false;  // 32-bit texels: stored B, G, R; without an alpha
  size_t data = 0;                             // where the levels start
  size_t LevelBytes(uint32_t level) const {
    const size_t w = std::max(1u, width >> level), h = std::max(1u, height >> level);
    return block_bytes ? (w + 3) / 4 * ((h + 3) / 4) * block_bytes : w * h * 4;
  }
};

std::optional<Dds> ReadDds(const std::vector<uint8_t>& file, std::string& error) {
  auto refuse = [&](std::string why) {
    error = std::move(why);
    return std::nullopt;
  };
  if (file.size() < 128 || LE32(file, 4) != 124) return refuse("not a whole DDS file");
  Dds dds;
  dds.height = LE32(file, 12);
  dds.width = LE32(file, 16);
  dds.levels = std::max(1u, LE32(file, 28));
  dds.data = 128;
  if (!dds.width || !dds.height || dds.width > kMostTexels || dds.height > kMostTexels) return refuse("a wrong size");
  if (LE32(file, 112) & 0x200200) return refuse("a cube or a volume, only flat images are taken");
  const uint32_t flags = LE32(file, 80), code = LE32(file, 84);
  auto four = [](const char* c) {
    return uint32_t(uint8_t(c[0])) | uint32_t(uint8_t(c[1])) << 8 | uint32_t(uint8_t(c[2])) << 16 |
           uint32_t(uint8_t(c[3])) << 24;
  };
  auto blocks = [&](TEXTURE_FORMAT format, uint32_t bytes, uint32_t channels = 4) {
    dds.format = format;
    dds.block_bytes = bytes;
    dds.channels = channels;
  };
  if (flags & 0x4) {  // a four-character code
    if (code == four("DXT1")) {
      blocks(TEX_FORMAT_BC1_UNORM, 8);
    } else if (code == four("DXT2") || code == four("DXT3")) {
      blocks(TEX_FORMAT_BC2_UNORM, 16);
    } else if (code == four("DXT4") || code == four("DXT5")) {
      blocks(TEX_FORMAT_BC3_UNORM, 16);
    } else if (code == four("ATI1") || code == four("BC4U")) {
      blocks(TEX_FORMAT_BC4_UNORM, 8, 1);
    } else if (code == four("ATI2") || code == four("BC5U")) {
      blocks(TEX_FORMAT_BC5_UNORM, 16, 2);
    } else if (code == four("DX10")) {
      if (file.size() < 148) return refuse("not a whole DDS file");
      dds.data = 148;
      if (LE32(file, 132) != 3 || (LE32(file, 136) & 4) || LE32(file, 140) > 1) {
        return refuse("a cube, a volume or an array, only flat images are taken");
      }
      // DXGI's numbers. The _SRGB ones hold the same bytes: the game's own colors have no such mark either.
      switch (const uint32_t dxgi = LE32(file, 128)) {
        case 28: case 29: dds.format = TEX_FORMAT_RGBA8_UNORM; break;
        case 87: case 91: dds.format = TEX_FORMAT_RGBA8_UNORM, dds.swap_red_blue = true; break;
        case 88: case 93: dds.format = TEX_FORMAT_RGBA8_UNORM, dds.swap_red_blue = dds.opaque = true; break;
        case 71: case 72: blocks(TEX_FORMAT_BC1_UNORM, 8); break;
        case 74: case 75: blocks(TEX_FORMAT_BC2_UNORM, 16); break;
        case 77: case 78: blocks(TEX_FORMAT_BC3_UNORM, 16); break;
        case 80: blocks(TEX_FORMAT_BC4_UNORM, 8, 1); break;
        case 83: blocks(TEX_FORMAT_BC5_UNORM, 16, 2); break;
        case 98: case 99: blocks(TEX_FORMAT_BC7_UNORM, 16); break;
        default: return refuse(std::format("DXGI format {} is not taken (BC1 to BC5, BC7 and 8-bit RGBA are)", dxgi));
      }
    } else {
      return refuse("its format is not taken (DXT1, DXT3, DXT5, BC4, BC5, BC7 and 8-bit RGBA are)");
    }
  } else if ((flags & 0x40) && LE32(file, 88) == 32 && LE32(file, 96) == 0x0000FF00 &&
             ((LE32(file, 92) == 0x000000FF && LE32(file, 100) == 0x00FF0000) ||
              (LE32(file, 92) == 0x00FF0000 && LE32(file, 100) == 0x000000FF))) {
    dds.format = TEX_FORMAT_RGBA8_UNORM;
    dds.swap_red_blue = LE32(file, 92) == 0x00FF0000;
    dds.opaque = !(flags & 0x1);
  } else {
    return refuse("its format is not taken (DXT1, DXT3, DXT5, BC4, BC5, BC7 and 8-bit RGBA are)");
  }
  uint32_t most = 1;
  while (std::max(dds.width, dds.height) >> most) ++most;
  dds.levels = std::min(dds.levels, most);
  size_t end = dds.data;
  for (uint32_t level = 0; level < dds.levels; ++level) end += dds.LevelBytes(level);
  if (end > file.size()) return refuse("the file is cut: not all its levels are there");
  return dds;
}

bool TakeDds(std::vector<uint8_t> file, TextureImage& image, std::string& error) {
  const std::optional<Dds> dds = ReadDds(file, error);
  if (!dds) return false;
  image.width = dds->width;
  image.height = dds->height;
  image.format = dds->format;
  image.channels = dds->channels;
  image.levels.clear();
  size_t at = dds->data;
  for (uint32_t level = 0; level < dds->levels; ++level) {
    const uint32_t w = std::max(1u, dds->width >> level);
    image.levels.push_back({at, dds->block_bytes ? (w + 3) / 4 * dds->block_bytes : w * 4});
    at += dds->LevelBytes(level);
  }
  image.data = std::move(file);
  if (dds->swap_red_blue || dds->opaque) {
    for (size_t i = dds->data; i + 3 < at; i += 4) {
      if (dds->swap_red_blue) std::swap(image.data[i], image.data[i + 2]);
      if (dds->opaque) image.data[i + 3] = 255;
    }
  }
  if (!dds->block_bytes && dds->levels == 1) {
    image.data.erase(image.data.begin(), image.data.begin() + ptrdiff_t(dds->data));
    MakeMips(image);
  }
  return true;
}

}  // namespace

std::string FileNameUtf8(const std::filesystem::path& file) {
  const std::u8string name = file.filename().u8string();
  return std::string(name.begin(), name.end());
}

bool IsTextureImage(const std::filesystem::path& file) {
  std::string ext = FileNameUtf8(file.extension());
  std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
  return ext == ".dds" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
}

std::vector<uint8_t> ReadImageFile(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary | std::ios::ate);
  const std::streamoff size = in ? std::streamoff(in.tellg()) : 0;
  if (size <= 0 || size > (std::streamoff(1) << 30)) return {};
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  in.seekg(0);
  if (!in.read(reinterpret_cast<char*>(bytes.data()), size)) return {};
  return bytes;
}

uint64_t TextureImageBytes(const std::vector<uint8_t>& file) {
  if (IsDds(file)) {
    std::string error;
    const std::optional<Dds> dds = ReadDds(file, error);
    if (!dds) return 0;
    if (!dds->block_bytes && dds->levels == 1) return RgbaBytes(dds->width, dds->height, true);  // its mips are made
    uint64_t bytes = 0;
    for (uint32_t level = 0; level < dds->levels; ++level) bytes += dds->LevelBytes(level);
    return bytes;
  }
  int w = 0, h = 0, channels = 0;
  if (file.empty() || !stbi_info_from_memory(file.data(), int(file.size()), &w, &h, &channels) || w <= 0 || h <= 0) {
    return 0;
  }
  return RgbaBytes(uint32_t(w), uint32_t(h), true);
}

bool ReadTextureImage(std::vector<uint8_t> file, float brightness, TextureImage& image, std::string& error) {
  image.levels.clear();
  if (file.empty()) {
    error = "the file could not be read";
    return false;
  }
  if (IsDds(file)) return TakeDds(std::move(file), image, error);
  int w = 0, h = 0, channels = 0;
  stbi_uc* pixels = stbi_load_from_memory(file.data(), int(file.size()), &w, &h, &channels, 4);
  if (!pixels || w <= 0 || h <= 0 || w > int(kMostTexels) || h > int(kMostTexels)) {
    error = pixels ? "a wrong size" : stbi_failure_reason();
    if (pixels) stbi_image_free(pixels);
    return false;
  }
  image.width = uint32_t(w);
  image.height = uint32_t(h);
  image.format = TEX_FORMAT_RGBA8_UNORM;
  image.channels = 4;
  std::vector<uint8_t>& base = image.data;
  base.assign(pixels, pixels + size_t(w) * h * 4);
  stbi_image_free(pixels);
  if (brightness < 0.0f) {
    double sum = 0.0;
    for (size_t i = 0; i < base.size(); i += 4) sum += 0.2126 * base[i] + 0.7152 * base[i + 1] + 0.0722 * base[i + 2];
    const double luminance = sum / (double(w) * h * 255.0);
    brightness = luminance > kAutoLuminance ? std::max(kAutoLeast, float(kAutoLuminance / luminance)) : 1.0f;
  }
  image.brightness = std::clamp(brightness, 0.0f, 1.0f);
  if (image.brightness < 1.0f) {
    const uint32_t factor = uint32_t(std::lround(image.brightness * 256.0f));
    for (size_t i = 0; i < base.size(); i += 4) {
      for (size_t c = 0; c < 3; ++c) base[i + c] = uint8_t((base[i + c] * factor + 128) >> 8);
    }
  }
  MakeMips(image);
  return true;
}

}  // namespace native_x_renderer

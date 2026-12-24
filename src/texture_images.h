// NativeXRenderer - image files ready to be textures (D176, D177, D-next-10): PNG, JPEG, BMP and TGA decoded with mips
// made here, and DDS files taken as they are, their blocks and mips straight to the GPU.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "GraphicsTypes.h"

namespace native_x_renderer {

struct TextureImage {
  std::string file;  // its name, UTF-8, for the log
  uint32_t width = 0, height = 0;
  Diligent::TEXTURE_FORMAT format = Diligent::TEX_FORMAT_RGBA8_UNORM;
  // What the file holds: 4, a picture as it looks on the screen; 1 and 2 (BC4, BC5), a texture's own first channels.
  uint32_t channels = 4;
  float brightness = 1.0f;  // as applied (an automatic one resolved)
  struct Level {
    size_t offset = 0;
    uint32_t stride = 0;  // a row of texels, or of blocks, in bytes
  };
  std::vector<Level> levels;  // the base first
  std::vector<uint8_t> data;
};

// A file's name in UTF-8.
std::string FileNameUtf8(const std::filesystem::path& file);

// Whether a folder's file is an image by its extension: .png, .jpg, .jpeg, .bmp, .tga or .dds.
bool IsTextureImage(const std::filesystem::path& file);

// The whole file; empty when it cannot be read.
std::vector<uint8_t> ReadImageFile(const std::filesystem::path& file);

// The memory the image will take as a texture, from its header; 0 when it is not an image known here.
uint64_t TextureImageBytes(const std::vector<uint8_t>& file);

// A file's image; false with `error` saying why. `brightness`: the colors times it, toward black (kAutoBrightness: as
// much as the average luminance is above kAutoLuminance, to at most kAutoLeast); a DDS stays as it is.
bool ReadTextureImage(std::vector<uint8_t> file, float brightness, TextureImage& image, std::string& error);

}  // namespace native_x_renderer

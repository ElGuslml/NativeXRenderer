// NativeXRenderer - a game's textures replaced by images (D176, D177, D-next-10).
//
// A guest texture is known by the hash of its base level's guest bytes (GuestTextures: XXH3 of the tiled, big-endian
// data, the same in every run while the game loads the same texture). Two ways to replace one:
// - Folders: an image named by that hash (its 16 hexadecimal digits first, anything after them; .dds, .png, .jpg, .jpeg,
//   .bmp or .tga; subfolders searched too). First the texture packs the game gives (native_x_renderer.h's
//   SetTexturePacks, a later one over an earlier one), then D176's own folder, native_x_renderer_texture_replacements
//   (relative to the game's executable), over all of them.
// - D177, the game's choice at run time (ReplaceTexture, PreloadTextureImage): any image file for a hash, with a
//   brightness, changed whenever the game asks (a random note highway per song); it wins over the folders'.
// A texture the game copied with other bytes takes the folders' image of its original (SetTextureCopy, D-next-9).
//
// The folders' images (D-next-10) are read on a worker thread when the game first draws their texture, which shows as its own until
// then; a few of them are read at the start. They stay within a memory budget, those not drawn for a while given up first.
//
// An image is what the screen shows: whatever order the guest's format keeps its channels in, the view of the image
// undoes the guest's swizzle, which the shader still applies. BC4 and BC5 files hold the texture's own channels instead.

#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <native_x_renderer/native_x_renderer.h>

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Texture.h"

#include "texture_images.h"

namespace native_x_renderer {

class TextureReplacements {
 public:
  ~TextureReplacements();

  // Starts the worker that finds the folders' images and reads them.
  void Initialize(Diligent::IRenderDevice* device);
  // On the renderer thread, once a frame: the images read since are taken, and the game's choices applied.
  void BeginFrame();
  // The view of the image replacing a texture whose base level hashed to `hash`, or null. `swizzle`: what the shader
  // gets in each component from the host texture (3 bits each: 0-3 its R, G, B, A, 4 zero, 5 one), the fetch's swizzle
  // through the host format's; `channels`: how many the guest's format has (1, 2 or 4).
  Diligent::ITextureView* Find(uint64_t hash, uint32_t swizzle, uint32_t channels);

 private:
  // An image as a texture, with a view for each order of channels it was asked in.
  struct Picture {
    std::string file;
    uint32_t channels = 4;
    uint64_t bytes = 0;
    Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
    std::vector<std::pair<uint32_t, Diligent::RefCntAutoPtr<Diligent::ITextureView>>> views;
  };
  // A folder's file, as last seen on the disk.
  struct File {
    std::filesystem::path path;
    uint32_t folder = 0;  // in folders_
    std::filesystem::file_time_type time;
    uint64_t size = 0;
    bool operator==(const File& o) const { return path == o.path && time == o.time && size == o.size; }
  };
  using Files = std::unordered_map<uint64_t, File>;
  struct Entry {
    enum class State {
      kIdle,     // not asked for
      kQueued,   // the worker has it
      kWaiting,  // asked for, and the budget has no room for it
      kDone,     // `picture` is the file's, or the file could not be read
    };
    File file;
    State state = State::kIdle;
    Picture picture;     // maybe an earlier version's, while a changed file is read
    uint64_t bytes = 0;  // kWaiting: the room it needs
    uint64_t asked = 0;  // the last frame the game drew its texture
    bool used = false;   // drawn with it, logged
  };
  struct Result {
    uint64_t hash = 0;
    File file;
    bool no_room = false;
    uint64_t bytes = 0;
    Picture picture;  // no texture: it could not be read
  };
  // D177: an image the game chose.
  struct Chosen {
    Picture picture;
    std::filesystem::path image;
    float brightness = 1.0f;
  };

  // The worker's.
  void Work();
  Files Scan(bool first) const;
  Result Load(uint64_t hash, const File& file);

  bool Make(const TextureImage& image, const char* name, Picture& picture) const;
  Diligent::ITextureView* View(Picture& picture, uint32_t swizzle, uint32_t channels);
  // The renderer thread's.
  void TakeFiles(Files files);
  void TakeResult(Result result);
  void Queue(uint64_t hash, Entry& entry, bool first);
  void Retire(Picture& picture, bool budgeted);
  void MakeRoom();
  void ApplyChoices();

  Diligent::IRenderDevice* device_ = nullptr;
  std::vector<TexturePack> folders_;  // the packs in their order, then D176's own folder
  uint64_t budget_ = 0;               // in bytes, for the folders' images
  bool reload_ = false;               // native_x_renderer_texture_reload
  std::atomic<bool> log_each_{false};  // each image drawn, in the log
  std::atomic<uint64_t> memory_{0};   // of the folders' images

  std::thread worker_;
  std::mutex mutex_;  // guards the five below
  std::condition_variable wake_;
  bool stop_ = false;
  std::deque<std::pair<uint64_t, File>> queue_;
  std::vector<Result> results_;
  std::unique_ptr<Files> files_;     // a new list of the folders' files
  std::atomic<bool> pending_{false};  // results_ or files_ has something

  // The renderer thread's.
  std::unordered_map<uint64_t, Entry> entries_;       // the folders' images
  std::vector<uint64_t> waiting_;                     // those in kWaiting
  std::unordered_map<uint64_t, Chosen> chosen_;       // D177's
  std::unordered_map<uint64_t, uint64_t> copies_;     // D-next-9's: copy -> original
  uint64_t chosen_version_ = 0;                       // the requests' version applied
  // Textures given up while queued draws or the record thread may still name their views, freed later.
  std::vector<std::pair<uint64_t, Picture>> retired_;
  uint64_t frame_ = 0;
  uint32_t loaded_ = 0, given_up_ = 0;  // since the start, for the log
  uint64_t logged_frame_ = 0;
  uint32_t logged_loaded_ = 0;
  bool full_logged_ = false;
};

}  // namespace native_x_renderer

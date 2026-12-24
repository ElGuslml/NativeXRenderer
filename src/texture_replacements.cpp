// NativeXRenderer - see texture_replacements.h.

#include "texture_replacements.h"
#include "settings.h"

#include <rex/platform/file.h>
#include <rex/logging/log_category.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <chrono>
#include <format>
#include <optional>

#include "GraphicsAccessories.hpp"

namespace native_x_renderer {

using namespace Diligent;

namespace {

constexpr size_t kFew = 64;                // images: as many are read at the start, and logged one by one
constexpr size_t kFewChanges = 8;          // files changed while running: as many are logged one by one
constexpr uint64_t kUnusedFrames = 300;    // an image not drawn for this long may be given up for another
constexpr uint64_t kQueuedFrames = 8;      // no queued draw is older
constexpr auto kReloadEvery = std::chrono::milliseconds(500);
constexpr uint32_t kIdentity = 03210;      // the channels in their own order, 3 bits each

long long MillisecondsSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}

int HexDigit(std::filesystem::path::value_type c) {
  if (c >= '0' && c <= '9') return int(c - '0');
  if (c >= 'A' && c <= 'F') return int(c - 'A') + 10;
  if (c >= 'a' && c <= 'f') return int(c - 'a') + 10;
  return -1;
}

// The hash that names an image: its first 16 characters hexadecimal, and no 17th hexadecimal one.
std::optional<uint64_t> HashOf(const std::filesystem::path& file) {
  const std::filesystem::path::string_type stem = file.stem().native();
  if (stem.size() < 16 || (stem.size() > 16 && HexDigit(stem[16]) >= 0)) return std::nullopt;
  uint64_t hash = 0;
  for (size_t i = 0; i < 16; ++i) {
    const int digit = HexDigit(stem[i]);
    if (digit < 0) return std::nullopt;
    hash = hash << 4 | uint64_t(digit);
  }
  return hash;
}

std::string PathUtf8(const std::filesystem::path& path) {
  const std::u8string text = path.u8string();
  return std::string(text.begin(), text.end());
}

// The folders' images' memory: native_x_renderer_texture_memory_mb, or a share of the GPU's.
uint64_t MemoryBudget(IRenderDevice* device) {
  const int32_t setting = GetSettings().texture_memory_mb.Get();
  if (setting > 0) return uint64_t(setting) << 20;
  const GraphicsAdapterInfo& adapter = device->GetAdapterInfo();
  // On a GPU whose whole memory the CPU sees, all of it is counted as unified.
  const uint64_t memory = adapter.Memory.LocalMemory + adapter.Memory.UnifiedMemory;
  const bool shared = adapter.Type == ADAPTER_TYPE_INTEGRATED;
  return std::clamp<uint64_t>(shared ? memory / 8 : memory / 4, uint64_t(256) << 20, uint64_t(shared ? 1024 : 4096) << 20);
}

// D177: the game's choices, from any thread, and the images decoded for them on one worker thread.
struct Wanted {
  std::filesystem::path image;
  float brightness = 1.0f;
  bool operator==(const Wanted& o) const { return image == o.image && brightness == o.brightness; }
};

class Choices {
 public:
  ~Choices() {
    {
      std::lock_guard lock(mutex_);
      stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) worker_.join();
  }

  void Replace(uint64_t hash, const std::filesystem::path& image, float brightness) {
    std::lock_guard lock(mutex_);
    requested_[hash] = {image, brightness};
    if (!image.empty()) QueueLocked({image, brightness});
    ++version_;
  }

  void Preload(const std::filesystem::path& image, float brightness) {
    if (image.empty()) return;
    std::lock_guard lock(mutex_);
    QueueLocked({image, brightness});
  }

  void SetCopy(uint64_t copy, uint64_t original) {
    std::lock_guard lock(mutex_);
    copies_[copy] = original;
    ++version_;
  }

  std::unordered_map<uint64_t, uint64_t> Copies() {
    std::lock_guard lock(mutex_);
    return copies_;
  }

  uint64_t version() const { return version_.load(std::memory_order_acquire); }

  // The requests, with each image decoded so far (null while it is not).
  struct Request {
    uint64_t hash;
    Wanted wanted;
    std::shared_ptr<const TextureImage> decoded;
  };
  std::vector<Request> Requests(uint64_t& version) {
    std::lock_guard lock(mutex_);
    version = version_;
    std::vector<Request> out;
    for (const auto& [hash, wanted] : requested_) {
      std::shared_ptr<const TextureImage> found;
      for (const auto& [key, decoded] : cache_) {
        if (key == wanted) found = decoded;
      }
      out.push_back({hash, wanted, found});
    }
    return out;
  }

 private:
  void QueueLocked(const Wanted& wanted) {
    for (const auto& [key, decoded] : cache_) {
      if (key == wanted) return;
    }
    if (std::find(queue_.begin(), queue_.end(), wanted) != queue_.end()) return;
    queue_.push_back(wanted);
    if (!worker_.joinable()) worker_ = std::thread([this] { Work(); });
    wake_.notify_one();
  }

  void Work() {
    std::unique_lock lock(mutex_);
    for (;;) {
      wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
      if (stop_) return;
      Wanted wanted = queue_.front();
      queue_.pop_front();
      lock.unlock();
      auto decoded = std::make_shared<TextureImage>();
      decoded->file = FileNameUtf8(wanted.image);
      const auto start = std::chrono::steady_clock::now();
      std::string error;
      const bool read = ReadTextureImage(ReadImageFile(wanted.image), wanted.brightness, *decoded, error);
      const auto ms = MillisecondsSince(start);
      if (!read) REXLOG_WARN("[native_x_renderer] texture replacements: {} not taken: {}", decoded->file, error);
      lock.lock();
      if (!read) continue;
      REXLOG_INFO("[native_x_renderer] texture image {} decoded in {} ms ({}x{}, brightness {:.2f})",
                  decoded->file, ms, decoded->width, decoded->height, decoded->brightness);
      cache_.emplace_back(wanted, std::move(decoded));
      // Kept: the images asked for, and the two newest others (the preloads).
      size_t others = 0;
      for (size_t i = cache_.size(); i-- > 0;) {
        const bool asked = std::any_of(requested_.begin(), requested_.end(),
                                       [&](const auto& r) { return r.second == cache_[i].first; });
        if (!asked && ++others > 2) cache_.erase(cache_.begin() + ptrdiff_t(i));
      }
      ++version_;
    }
  }

  std::mutex mutex_;
  std::condition_variable wake_;
  std::thread worker_;
  bool stop_ = false;
  std::deque<Wanted> queue_;
  std::vector<std::pair<Wanted, std::shared_ptr<const TextureImage>>> cache_;
  std::unordered_map<uint64_t, Wanted> requested_;
  std::unordered_map<uint64_t, uint64_t> copies_;  // D-next-9: a copy's hash, its original's
  std::atomic<uint64_t> version_{0};
};

Choices& TheChoices() {
  static Choices choices;
  return choices;
}

// The packs the game gave (SetTexturePacks), taken when the renderer starts.
struct Packs {
  std::mutex mutex;
  std::vector<TexturePack> list;
};

Packs& ThePacks() {
  static Packs packs;
  return packs;
}

}  // namespace

void ReplaceTexture(uint64_t hash, const std::filesystem::path& image, float brightness) {
  TheChoices().Replace(hash, image, brightness);
}

void PreloadTextureImage(const std::filesystem::path& image, float brightness) {
  TheChoices().Preload(image, brightness);
}

void SetTextureCopy(uint64_t copy, uint64_t original) { TheChoices().SetCopy(copy, original); }

void SetTexturePacks(std::vector<TexturePack> packs) {
  std::lock_guard lock(ThePacks().mutex);
  ThePacks().list = std::move(packs);
}

TextureReplacements::~TextureReplacements() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void TextureReplacements::Initialize(IRenderDevice* device) {
  device_ = device;
  {
    std::lock_guard lock(ThePacks().mutex);
    folders_ = ThePacks().list;
  }
  if (const std::string setting = GetSettings().texture_replacements.Get(); !setting.empty()) {
    std::filesystem::path folder = std::filesystem::path(std::u8string(setting.begin(), setting.end()));
    if (folder.is_relative()) folder = rex::platform::GetExecutableFolder() / folder;
    folders_.push_back({"native_x_renderer_texture_replacements", std::move(folder)});
  }
  if (folders_.empty()) return;
  budget_ = MemoryBudget(device);
  reload_ = GetSettings().texture_reload.Get();
  worker_ = std::thread([this] {
#ifdef _WIN32
    SetThreadDescription(GetCurrentThread(), L"NativeXRenderer texture images");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
    Work();
  });
}

// Every image of the folders, one a hash: the last folder's; within a folder, the first by its path, so that the same
// folder always gives the same one.
TextureReplacements::Files TextureReplacements::Scan(bool first) const {
  Files files;
  std::vector<size_t> found(folders_.size()), covered(folders_.size());
  for (uint32_t i = 0; i < folders_.size(); ++i) {
    std::vector<std::pair<uint64_t, File>> here;
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(
             folders_[i].folder, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
      std::error_code ignored;
      const std::optional<uint64_t> hash = HashOf(it->path());
      if (!hash || !it->is_regular_file(ignored) || !IsTextureImage(it->path())) continue;
      here.push_back({*hash, {it->path(), i, it->last_write_time(ignored), it->file_size(ignored)}});
    }
    std::sort(here.begin(), here.end(), [](const auto& a, const auto& b) { return a.second.path < b.second.path; });
    for (auto& [hash, file] : here) {
      auto [at, added] = files.try_emplace(hash, file);
      if (added) {
        ++found[i];
      } else if (at->second.folder == i) {
        if (first) {
          REXLOG_WARN("[native_x_renderer] texture images: {} and {} name the same texture; the first is used",
                      PathUtf8(at->second.path), PathUtf8(file.path));
        }
      } else {
        ++found[i];
        ++covered[at->second.folder];
        at->second = std::move(file);
      }
    }
  }
  if (first) {
    for (size_t i = 0; i < folders_.size(); ++i) {
      if (!found[i]) {
        REXLOG_INFO("[native_x_renderer] texture images: none named by a texture's hash in {} ({})", folders_[i].name,
                    PathUtf8(folders_[i].folder));
      } else {
        REXLOG_INFO("[native_x_renderer] texture images: {} in {} ({}){}", found[i], folders_[i].name,
                    PathUtf8(folders_[i].folder),
                    covered[i] ? std::format(", {} of them covered by a later folder's", covered[i]) : std::string());
      }
    }
  }
  return files;
}

void TextureReplacements::Work() {
  const auto start = std::chrono::steady_clock::now();
  Files applied = Scan(true);
  REXLOG_INFO("[native_x_renderer] texture images: {} textures have one (found in {} ms); at most {} MB of them{}",
              applied.size(), MillisecondsSince(start), budget_ >> 20, reload_ ? ", changed files read again" : "");
  log_each_ = applied.size() <= kFew || GetSettings().texture_log.Get();
  Files last = applied;
  auto next_scan = std::chrono::steady_clock::now() + kReloadEvery;
  std::unique_lock lock(mutex_);
  files_ = std::make_unique<Files>(applied);
  pending_ = true;
  for (;;) {
    const auto ready = [this] { return stop_ || !queue_.empty(); };
    if (reload_) {
      wake_.wait_until(lock, next_scan, ready);
    } else {
      wake_.wait(lock, ready);
    }
    if (stop_) return;
    if (!queue_.empty()) {
      const auto [hash, file] = std::move(queue_.front());
      queue_.pop_front();
      lock.unlock();
      Result result;
      try {
        result = Load(hash, file);
      } catch (const std::exception& e) {  // no memory for it
        REXLOG_WARN("[native_x_renderer] texture images: {} not taken: {}", PathUtf8(file.path), e.what());
        result = {};
        result.hash = hash;
        result.file = file;
      }
      lock.lock();
      results_.push_back(std::move(result));
      pending_ = true;
    }
    if (!reload_ || std::chrono::steady_clock::now() < next_scan) continue;
    // A change is taken once two looks agree, so that a file is not read while a program writes it.
    lock.unlock();
    Files now = Scan(false);
    const bool changed = now == last && now != applied;
    if (changed) applied = now;
    last = std::move(now);
    next_scan = std::chrono::steady_clock::now() + kReloadEvery;
    lock.lock();
    if (changed) {
      files_ = std::make_unique<Files>(applied);
      pending_ = true;
    }
  }
}

TextureReplacements::Result TextureReplacements::Load(uint64_t hash, const File& file) {
  Result result;
  result.hash = hash;
  result.file = file;
  const auto start = std::chrono::steady_clock::now();
  std::vector<uint8_t> bytes = ReadImageFile(file.path);
  std::error_code gone;
  if (bytes.empty() && reload_ && !std::filesystem::exists(file.path, gone)) return result;  // the next look says so
  result.bytes = TextureImageBytes(bytes);
  if (result.bytes && memory_ + result.bytes > budget_) {
    result.no_room = true;
    return result;
  }
  TextureImage image;
  image.file = FileNameUtf8(file.path);
  std::string error;
  if (!ReadTextureImage(std::move(bytes), 1.0f, image, error)) {
    REXLOG_WARN("[native_x_renderer] texture images: {} not taken: {}", PathUtf8(file.path), error);
    return result;
  }
  const std::string name = std::format("NativeXRenderer replacement {:016X}", hash);
  if (!Make(image, name.c_str(), result.picture)) return result;
  result.picture.bytes = result.bytes;
  memory_ += result.bytes;
  if (log_each_) {
    REXLOG_INFO("[native_x_renderer] texture {:016X}: {} ready ({}x{}, {} levels, {}, {} ms)", hash, image.file, image.width,
                image.height, image.levels.size(), GetTextureFormatAttribs(image.format).Name, MillisecondsSince(start));
  }
  return result;
}

bool TextureReplacements::Make(const TextureImage& image, const char* name, Picture& picture) const {
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;  // what a 1D or 2D binding samples, as the guest textures
  desc.Width = image.width;
  desc.Height = image.height;
  desc.ArraySize = 1;
  desc.MipLevels = uint32_t(image.levels.size());
  desc.Format = image.format;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  std::vector<TextureSubResData> data;
  for (const TextureImage::Level& level : image.levels) {
    data.push_back(TextureSubResData{image.data.data() + level.offset, level.stride});
  }
  TextureData initial{data.data(), uint32_t(data.size())};
  const bool compressed = GetTextureFormatAttribs(image.format).ComponentType == COMPONENT_TYPE_COMPRESSED;
  picture = {};
  picture.file = image.file;
  picture.channels = image.channels;
  if (!compressed || device_->GetDeviceInfo().Features.TextureCompressionBC == DEVICE_FEATURE_STATE_ENABLED) {
    device_->CreateTexture(desc, &initial, &picture.texture);
  }
  if (!picture.texture) {
    REXLOG_WARN("[native_x_renderer] texture images: {} ({}x{}, {}) could not be made a texture", image.file, image.width,
                image.height, GetTextureFormatAttribs(image.format).Name);
    return false;
  }
  return true;
}

// The shader picks its components from the host texture by `swizzle`. The view gives each host component the channel of
// the picture that the shader puts it in, so the shader ends with the picture's own channels: a texture kept as B, G, R, A
// (8_8_8_8, 1_5_5_5), an alpha alone in a k_8.
ITextureView* TextureReplacements::View(Picture& picture, uint32_t swizzle, uint32_t channels) {
  constexpr uint32_t kOne = 5;
  uint32_t order = 0;
  for (uint32_t host = 0; host < 4; ++host) {
    uint32_t from = host;
    for (uint32_t c = 0; c < 4 && picture.channels != 2; ++c) {
      if (((swizzle >> (3 * c)) & 7) == host) {
        from = c;
        break;
      }
    }
    // A single channel is the texture's own, or a gray picture.
    if (picture.channels == 1) from = channels != 1 && from == 3 ? kOne : 0;
    order |= from << (3 * host);
  }
  if (order == kIdentity) return picture.texture->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  for (const auto& [known, view] : picture.views) {
    if (known == order) return view;
  }
  auto component = [&](uint32_t host) {
    const uint32_t from = (order >> (3 * host)) & 7;
    return from == kOne ? TEXTURE_COMPONENT_SWIZZLE_ONE : TEXTURE_COMPONENT_SWIZZLE(TEXTURE_COMPONENT_SWIZZLE_R + from);
  };
  TextureViewDesc desc;
  desc.Name = "NativeXRenderer replacement, its channels reordered";
  desc.ViewType = TEXTURE_VIEW_SHADER_RESOURCE;
  desc.Swizzle = {component(0), component(1), component(2), component(3)};
  RefCntAutoPtr<ITextureView> view;
  picture.texture->CreateView(desc, &view);
  return picture.views.emplace_back(order, std::move(view)).second;
}

void TextureReplacements::Queue(uint64_t hash, Entry& entry, bool first) {
  entry.state = Entry::State::kQueued;
  {
    std::lock_guard lock(mutex_);
    if (first) {
      queue_.emplace_front(hash, entry.file);
    } else {
      queue_.emplace_back(hash, entry.file);
    }
  }
  wake_.notify_one();
}

void TextureReplacements::Retire(Picture& picture, bool budgeted) {
  if (!picture.texture) return;
  if (budgeted) memory_ -= picture.bytes;
  retired_.emplace_back(frame_, std::move(picture));
  picture = {};
}

void TextureReplacements::TakeFiles(Files files) {
  const bool first = entries_.empty();
  size_t gone = 0, changed = 0;
  for (auto it = entries_.begin(); it != entries_.end();) {
    if (files.contains(it->first)) {
      ++it;
      continue;
    }
    if (++gone <= kFewChanges) {
      REXLOG_INFO("[native_x_renderer] texture {:016X}: {} is gone, its own again", it->first,
                  FileNameUtf8(it->second.file.path));
    }
    Retire(it->second.picture, true);
    it = entries_.erase(it);
  }
  const bool few = files.size() <= kFew;
  for (auto& [hash, file] : files) {
    Entry& entry = entries_[hash];
    if (entry.file == file) continue;
    const bool drawn = entry.asked != 0;
    entry.file = std::move(file);
    entry.used = false;
    if (drawn || few) {
      Queue(hash, entry, drawn);
    } else {
      entry.state = Entry::State::kIdle;
    }
    if (!first && ++changed <= kFewChanges) {
      REXLOG_INFO("[native_x_renderer] texture {:016X}: {} is new or changed", hash, FileNameUtf8(entry.file.path));
    }
  }
  if (gone > kFewChanges || changed > kFewChanges) {
    REXLOG_INFO("[native_x_renderer] texture images: {} gone, {} new or changed in all", gone, changed);
  }
}

void TextureReplacements::TakeResult(Result result) {
  auto it = entries_.find(result.hash);
  if (it == entries_.end() || !(it->second.file == result.file)) {  // the file changed meanwhile
    Retire(result.picture, true);
    return;
  }
  Entry& entry = it->second;
  if (result.no_room) {
    entry.bytes = result.bytes;
    const bool drawn = entry.asked && entry.asked + kUnusedFrames >= frame_;
    entry.state = drawn ? Entry::State::kWaiting : Entry::State::kIdle;
    if (drawn) waiting_.push_back(result.hash);
    return;
  }
  Retire(entry.picture, true);
  entry.picture = std::move(result.picture);
  entry.state = Entry::State::kDone;
  if (entry.picture.texture) ++loaded_;
}

// The images the game draws and the budget has no room for: those not drawn for a while make it, the longest ago first.
void TextureReplacements::MakeRoom() {
  std::erase_if(waiting_, [&](uint64_t hash) {
    auto it = entries_.find(hash);
    if (it == entries_.end() || it->second.state != Entry::State::kWaiting) return true;
    if (it->second.asked + kUnusedFrames >= frame_) return false;
    it->second.state = Entry::State::kIdle;
    return true;
  });
  if (waiting_.empty()) return;
  std::vector<std::pair<uint64_t, Entry*>> unused;
  uint64_t used = memory_, could_free = 0;
  for (auto& [hash, entry] : entries_) {
    if (!entry.picture.texture || entry.asked + kUnusedFrames >= frame_) continue;
    unused.emplace_back(entry.asked, &entry);
    could_free += entry.picture.bytes;
  }
  std::sort(unused.begin(), unused.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  size_t next = 0;
  std::erase_if(waiting_, [&](uint64_t hash) {
    Entry& entry = entries_.find(hash)->second;
    if (used - could_free + entry.bytes > budget_) {
      if (!full_logged_) {
        REXLOG_WARN("[native_x_renderer] texture images: no room for {}, {} of {} MB hold images in use; the game's own textures "
                    "are drawn instead of those left over (native_x_renderer_texture_memory_mb)",
                    FileNameUtf8(entry.file.path), (used - could_free) >> 20, budget_ >> 20);
      }
      full_logged_ = true;
      return false;
    }
    for (; used + entry.bytes > budget_; ++next) {
      Entry& other = *unused[next].second;
      used -= other.picture.bytes;
      could_free -= other.picture.bytes;
      Retire(other.picture, true);
      other.state = Entry::State::kIdle;
      ++given_up_;
    }
    used += entry.bytes;
    Queue(hash, entry, true);
    return true;
  });
}

void TextureReplacements::BeginFrame() {
  ++frame_;
  std::erase_if(retired_, [&](const auto& r) { return frame_ - r.first > kQueuedFrames; });
  if (pending_.load(std::memory_order_acquire)) {
    std::unique_ptr<Files> files;
    std::vector<Result> results;
    {
      std::lock_guard lock(mutex_);
      files = std::move(files_);
      results.swap(results_);
      pending_ = false;
    }
    if (files) TakeFiles(std::move(*files));
    for (Result& result : results) TakeResult(std::move(result));
  } else if (loaded_ != logged_loaded_ && frame_ - logged_frame_ >= 600) {
    REXLOG_INFO("[native_x_renderer] texture images: {} read since the start, {} of {} MB in use, {} given up, {} waiting for "
                "room",
                loaded_, memory_ >> 20, budget_ >> 20, given_up_, waiting_.size());
    logged_loaded_ = loaded_;
    logged_frame_ = frame_;
  }
  if (!waiting_.empty() && frame_ % 30 == 0) MakeRoom();
  ApplyChoices();
}

// D177: the game's choices, when they or the decoded images changed.
void TextureReplacements::ApplyChoices() {
  Choices& choices = TheChoices();
  if (choices.version() == chosen_version_) return;
  uint64_t version;
  std::vector<Choices::Request> requests = choices.Requests(version);
  chosen_version_ = version;
  copies_ = choices.Copies();
  for (const Choices::Request& request : requests) {
    auto it = chosen_.find(request.hash);
    if (request.wanted.image.empty()) {
      if (it != chosen_.end()) {
        Retire(it->second.picture, false);
        chosen_.erase(it);
        REXLOG_INFO("[native_x_renderer] texture {:016X}: its own again", request.hash);
      }
      continue;
    }
    if (!request.decoded) continue;  // still decoding: what it showed stays
    if (it != chosen_.end() && it->second.image == request.wanted.image &&
        it->second.brightness == request.wanted.brightness) {
      continue;
    }
    Chosen now;
    // D183: a texture another hash already shows with this image and brightness is shared, not made again (a game
    // that gives one picture to several textures: GH Aerosmith's 14 highways).
    auto same = std::find_if(chosen_.begin(), chosen_.end(), [&](const auto& c) {
      return c.first != request.hash && c.second.image == request.wanted.image &&
             c.second.brightness == request.wanted.brightness && c.second.picture.texture;
    });
    if (same != chosen_.end()) {
      now.picture = same->second.picture;
    } else if (!Make(*request.decoded, std::format("NativeXRenderer replacement {:016X}", request.hash).c_str(),
                     now.picture)) {
      continue;
    }
    now.image = request.wanted.image;
    now.brightness = request.wanted.brightness;
    REXLOG_INFO("[native_x_renderer] texture {:016X}: now {} ({}x{}, brightness {:.2f})", request.hash,
                request.decoded->file, request.decoded->width, request.decoded->height, request.decoded->brightness);
    if (it != chosen_.end()) {
      Retire(it->second.picture, false);
      it->second = std::move(now);
    } else {
      chosen_.emplace(request.hash, std::move(now));
    }
  }
}

ITextureView* TextureReplacements::Find(uint64_t hash, uint32_t swizzle, uint32_t channels) {
  auto chosen = chosen_.find(hash);
  if (chosen != chosen_.end()) return View(chosen->second.picture, swizzle, channels);
  if (entries_.empty()) return nullptr;
  auto it = entries_.find(hash);
  if (it == entries_.end()) {
    // D-next-9: the game's copy of a texture, by the original's image.
    auto copy = copies_.find(hash);
    if (copy != copies_.end()) it = entries_.find(copy->second);
  }
  if (it == entries_.end()) return nullptr;
  Entry& entry = it->second;
  entry.asked = frame_;
  if (!entry.picture.texture) {
    if (entry.state == Entry::State::kIdle) Queue(it->first, entry, true);
    return nullptr;
  }
  if (!entry.used) {
    entry.used = true;
    if (log_each_) REXLOG_INFO("[native_x_renderer] texture {:016X}: drawn with {}", hash, entry.picture.file);
  }
  return View(entry.picture, swizzle, channels);
}

}  // namespace native_x_renderer

// NativeXRenderer - the debug keys of the trace (F9) and the observer (F10) (internal, D195).
//
// With the old SDK they were the UI's key binds (rex::ui::RegisterBind). With SDK 0.13 the native driver listens to
// the window's keys (IUISystem::AddEventListener) and hands each key press to OnHotkey.

#include "internal.h"

#include <mutex>
#include <string>
#include <vector>

#include <rex/input_keys.h>
#include <rex/logging/log_category.h>

namespace native_x_renderer::internal {

namespace {

struct Hotkey {
  rex::KeyChord chord;
  void (*action)();
};

std::mutex g_mutex;
std::vector<Hotkey> g_hotkeys;

}  // namespace

void RegisterHotkey(const char* name, const char* key, const char* description, void (*action)()) {
  auto chord = rex::ParseKeyChord(key);
  if (!chord) {
    REXLOG_WARN("[native_x_renderer] {} ({}): the key {} is not a key chord", name, description, key);
    return;
  }
  std::lock_guard lock(g_mutex);
  g_hotkeys.push_back({*chord, action});
}

bool OnHotkey(const rex::InputEvent& event) {
  if (event.type != rex::InputEvent::Type::kKeyDown || event.repeat) return false;
  const rex::KeyChord pressed{event.key, event.modifiers};
  std::lock_guard lock(g_mutex);
  for (const Hotkey& hotkey : g_hotkeys) {
    if (hotkey.chord == pressed) {
      hotkey.action();
      return true;
    }
  }
  return false;
}

}  // namespace native_x_renderer::internal

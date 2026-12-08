// NativeXRenderer's version (CHANGELOG.md, docs/decisions.md D198). CMakeLists.txt reads the three numbers from the
// lines below: keep their form.
//
// MAJOR.MINOR is the interface a game uses: include/native_x_renderer/ (the hooks, the calls, the profile and the setup
// calls) and the native_x_renderer.* settings. MINOR goes up when that interface changes (added, removed or changed),
// MAJOR stays 0 until the interface is declared stable. PATCH goes up for a release that a game takes without changing
// its side. Each release is a tag vMAJOR.MINOR.PATCH.

#pragma once

#define NATIVE_X_RENDERER_VERSION_MAJOR 0
#define NATIVE_X_RENDERER_VERSION_MINOR 11
#define NATIVE_X_RENDERER_VERSION_PATCH 0

#define NATIVE_X_RENDERER_VERSION_TEXT_(x) #x
#define NATIVE_X_RENDERER_VERSION_TEXT(x) NATIVE_X_RENDERER_VERSION_TEXT_(x)
#define NATIVE_X_RENDERER_VERSION_STRING                                                                    \
  NATIVE_X_RENDERER_VERSION_TEXT(NATIVE_X_RENDERER_VERSION_MAJOR)                                           \
  "." NATIVE_X_RENDERER_VERSION_TEXT(NATIVE_X_RENDERER_VERSION_MINOR) "." NATIVE_X_RENDERER_VERSION_TEXT( \
      NATIVE_X_RENDERER_VERSION_PATCH)

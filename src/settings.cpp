#include "settings.h"

namespace native_x_renderer {

Settings& GetSettings() {
  static Settings settings;
  return settings;
}

}  // namespace native_x_renderer

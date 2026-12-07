// SPDX-License-Identifier: GPL-2.0-or-later
#include "graphics/gr2port/switch2/horizon-window.h"
#include "graphics/gr2port/window.h"

namespace Gr2Port::Window {

Size PixelSize() {
    Size size{};
    gr2_horizon_size(&size.width, &size.height);
    return size;
}

} // namespace Gr2Port::Window

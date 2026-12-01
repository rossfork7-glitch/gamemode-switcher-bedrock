#pragma once

namespace gms::switcher {

// The Java Edition game mode switcher: hold F3, press F4 to open it and to pick the
// next mode, release F3 to switch. Esc closes it without switching.
void install();

void uninstall();

} // namespace gms::switcher

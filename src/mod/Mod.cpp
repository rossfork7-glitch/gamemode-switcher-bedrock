#include "mod/Mod.h"

#include "ll/api/mod/RegisterHelper.h"

#include "mod/Switcher.h"

namespace gms {

Mod& Mod::getInstance() {
    static Mod instance;
    return instance;
}

bool Mod::load() { return true; }

bool Mod::enable() {
    switcher::install();
    getSelf().getLogger().info("Ready: hold F3 and press F4 to switch game mode");
    return true;
}

bool Mod::disable() {
    switcher::uninstall();
    return true;
}

} // namespace gms

LL_REGISTER_MOD(gms::Mod, gms::Mod::getInstance());

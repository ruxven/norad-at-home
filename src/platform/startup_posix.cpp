#ifndef _WIN32
#include "../hud.hpp"

namespace hud {

// M5B: Linux has no desktop startup shortcut yet. Report an explicit disabled
// state so the Settings checkbox is unavailable instead of faking success.
// Autostart integration is tracked for M7 (XDG .desktop entry).
StartupShortcut StartupShortcut::currentUser() { return {}; }
bool StartupShortcut::upgradeLegacyLink(const StartupShortcut&) const { return false; }
bool StartupShortcut::enabled() const { return false; }
bool StartupShortcut::setEnabled(bool enable) const { return !enable; }

} // namespace hud
#endif

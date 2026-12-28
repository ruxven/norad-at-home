#ifndef _WIN32
#include "../instruments.hpp"

namespace hud {

// M2's Qt shell supplies monitors from QGuiApplication on Linux.
vector<Screen> screens() {
    return {};
}

} // namespace hud
#endif

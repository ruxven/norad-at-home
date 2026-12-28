#pragma once
#include <string>
namespace hud {
// Returns the raw bytes of a bundled RCDATA resource, or an empty string when
// the resource is unavailable. ID numbers match src/hud.rc.
std::string resourceData(unsigned id);
bool resourceAvailable(unsigned id);
}

#pragma once

#include <windows.h>

namespace lr {

// Displays a translucent overlay allowing the user to drag-select a screen region.
// Returns true if a valid region was selected (in virtual screen coordinates).
bool PickScreenRegion(HWND owner, RECT& outRect);

} // namespace lr

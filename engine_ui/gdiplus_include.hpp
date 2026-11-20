#pragma once

// Includes <gdiplus.h> in a way that works with NOMINMAX (the GDI+ headers
// expect unqualified min/max to be available inside the Gdiplus namespace).

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>

namespace Gdiplus
{
    using std::max;
    using std::min;
} // namespace Gdiplus

#include <gdiplus.h>

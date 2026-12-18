#pragma once
#include "common.hpp"

// Windows SDK 10.0.19041 uses unqualified min/max inside GdiplusTypes.h.
// Keep NOMINMAX and provide the standard functions only in that namespace.
#ifdef _MSC_VER
namespace Gdiplus {
using std::min;
using std::max;
}
#endif
#include <gdiplus.h>

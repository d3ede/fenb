#pragma once
#include "../common.hpp"
#include "engine_switch.hpp"
namespace performance {
void initializeInput();
void presentationWindow(HWND);
// The registered proxy owns the outer interface. Both views share its refcount.
using AttachView = bool (*)(IUnknown *, IUnknown *, void (*)(IUnknown *) noexcept);
void wrap(IDirect3D9 **, AttachView);
bool nativePoses();
void observeAnimation(void *model, void *table, void *sampler) noexcept;
}

#pragma once
#include "common.hpp"

namespace flycam::screenshot {
// Resolve relative to the host executable, even when the launcher changes cwd.
std::wstring directory();
bool save(IDirect3DDevice9 *device,const std::wstring &directory,std::wstring &path) noexcept;
}

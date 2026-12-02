#pragma once
#include <windows.h>
#include <filesystem>

inline bool FENBModPath(const std::filesystem::path& module) {
    return _wcsicmp(module.parent_path().filename().c_str(),L"mods")==0 ||
        _wcsicmp(module.filename().c_str(),L"FENB.dll")==0;
}
inline std::filesystem::path FENBDataDirectory(const std::filesystem::path& module) {
    const auto directory=module.parent_path();
    // Keep existing game-root settings and custom profiles when moving the DLL.
    return _wcsicmp(directory.filename().c_str(),L"mods")==0 ? directory.parent_path() : directory;
}
inline bool FENBModInstallation() {
    HMODULE module=nullptr; wchar_t file[32768]{};
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&FENBModInstallation),&module)) return true;
    const auto size=GetModuleFileNameW(module,file,32768);
    return !size || size>=32768 || FENBModPath(file);
}

#include "mod_layout.hpp"
#include <cassert>
#include <iostream>
int main() {
    const auto root=std::filesystem::absolute(L"build/mod-layout-game");
    assert(FENBDataDirectory(root/L"mods"/L"FENB.dll")==root);
    assert(FENBDataDirectory(root/L"MODS"/L"FENB.asi")==root);
    assert(FENBDataDirectory(root/L"d3d9.dll")==root);
    assert(FENBModPath(root/L"mods"/L"other.asi"));
    assert(FENBModPath(root/L"FENB.dll"));
    assert(!FENBModPath(root/L"d3d9.dll"));
    assert(!FENBModInstallation()); // This executable is a disposable developer test.
    std::cout<<"Mod layout keeps game-root settings/profiles and isolates legacy updates\n";
}

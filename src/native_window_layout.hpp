#pragma once
#include "native_binding.hpp"

// CWndWorld gained 32 bytes before its command/input state in the December
// client. Resolve the members we read from their native uses, checking CWorld and
// CMover accesses against the selected profile.
namespace native_window_layout {
struct Layout {
    DWORD selected=0x1090,command=0x164c,autoAttack=0x2000,timer=0x1148,roll=0x2008;
};
inline Layout current;
inline bool discover(HMODULE image,Layout &out) {
    client_detail::Image scan(image);
    const DWORD selected=scan.find("FF B6 AC 00 00 00 8B CE FF B6 A8 00 00 00 6A 00 E8 ?? ?? ?? ?? C7 86 ?? ?? ?? ?? 00 00 00 00 8D 46 45 8A 00 33 FF");
    const DWORD command=scan.find("8B 86 ?? ?? ?? ?? 8B 79 ?? 3D FF FF FF 7F 75 0D 57 8B CE E8 ?? ?? ?? ?? E9 ?? ?? ?? ?? 83 F8 FF 74 11");
    const DWORD attack=scan.find("80 7E 45 00 75 0D 83 BE ?? ?? ?? ?? 00 0F 84 ?? ?? ?? ?? A1 ?? ?? ?? ?? 83 B8 ?? 11 00 00 05 0F 84 ?? ?? ?? ?? 83 BE ?? ?? ?? ?? 00 75 27 83 BE ?? ?? ?? ?? 00");
    const DWORD timer=scan.find("8B 86 ?? ?? ?? ?? 8D 8E ?? ?? ?? ?? 8B 40 08 FF D0 83 F8 01 0F 85 ?? ?? ?? ?? 85 FF 74 37");
    const DWORD roll=scan.find("80 7C 24 1F 00 F3 0F 10 86 ?? ?? ?? ?? 74 5C F3 0F 5C 05 ?? ?? ?? ?? F3 0F 10 0D ?? ?? ?? ?? 0F 2F C8 F3 0F 11 86 ?? ?? ?? ?? 76 0A C7 86 ?? ?? ?? ?? 00 00 34 C2");
    if(!selected || !command || !attack || !timer || !roll)return false;
    const auto &profile=native_binding::cached.layout;
    if(BYTE(scan.value(command+8))!=profile.selection || scan.value(attack+26)!=profile.goal)return false;
    Layout found{scan.value(selected+23),scan.value(command+2),scan.value(attack+8),scan.value(timer+2),scan.value(roll+9)};
    const DWORD shift=found.selected-0x1090;
    if(shift>0x60 || (shift&3) || found.command!=0x164c+shift || found.autoAttack!=0x2000+shift ||
       found.timer!=0x1148+shift || found.roll!=0x2008+shift || scan.value(timer+8)!=found.timer ||
       scan.value(attack+39)!=found.autoAttack || scan.value(attack+48)!=found.selected)return false;
    // All eight load/store displacements must describe the same roll field.
    const DWORD operands[]={9,38,46,133,141,215,243,251};
    for(DWORD offset:operands)if(scan.value(roll+offset)!=found.roll)return false;
    out=found;return true;
}
}

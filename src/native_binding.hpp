#pragma once
#include "client_layout.hpp"
#include "native_patch.hpp"
#include "generated/expanded_bindings.hpp"
#include <array>

// Reference RVAs are stable IDs, never addresses in a rebuilt client. Resolve
// every required code/data dependency before allowing any native hybrid patch.
namespace native_binding {
// A single profile owns the complete field layout. Never combine members
// or instruction probes from two builds.
struct Layout {
    DWORD action=0x324,flags=0x328,fuel=0x700,attackCount=0x720,periodic=0x9f4;
    DWORD ripple=0xd1c,scale=0xd48,goal=0x1180,target=0x1194,processCount=0x11c8;
    DWORD worldId=0,selection=0x20,device=0x6c;
    bool expanded() const { return worldId!=0; }
};
inline constexpr Layout Expanded{0x328,0x32c,0x708,0x728,0x9fc,0xd24,0xd50,0x1188,0x119c,0x11d0,4,0x24,0x70};

// Bytes preceding a function across an INT3 alignment gap belong to its
// neighbour. Retain the prefix if it contains a checked reference.
inline unsigned prefix(size_t i) {
    const auto &s=catalog::specs[i];
    // The guild singleton shares its prologue and body with another factory.
    if(s.reference==0xd5e00 || s.kind!=catalog::Kind::Code || s.offset<2 ||
       std::strncmp(s.probe+3*(s.offset-2),"cc cc ",6)!=0)return 0;
    for(const auto &c:catalog::checks)if(c.source==i && c.offset<s.offset)return 0;
    return s.offset;
}
// The instruction families still need to be known. Within those families
// read the common shifts from independent native uses, then check every
// reviewed operand (including the high byte) against the inferred layout.
inline bool inferLayout(const client_detail::Image &scan,Layout &out) {
    const auto action=scan.find("8B 88 ?? 03 00 00 85 C9 0F 84 ?? ?? ?? ?? 8B 49 08 8B C1 83 E0 08 81 E1 00 01 00 00 0B C1 0F 85");
    const auto fuel=scan.find("83 B8 ?? 07 00 00 00 7F 1F 6A 00 6A 00 6A 00 6A 00 C7 80 ?? 07 00 00 00 00 00 00 8B CE 8B 06 6A 00 6A 18 FF 50 04");
    const auto record=scan.find("04 00 00 00 89 86 ?? 11 00 00 89 BE ?? 11 00 00 C7 86 ?? 11 00 00 00 00 00 00 C7 86 ?? 11 00 00");
    const auto device=scan.find("C7 04 24 00 00 20 41 EB 07 C7 04 24 00 00 80 40 FF 77 ?? FF 10 A1 ?? ?? ?? ?? 85 C0 74 48");
    if(!action || !fuel || !record || !device)return false;
    const DWORD early=scan.value(action+2)-0x324,late=scan.value(fuel+2)-0x700;
    const DWORD world=BYTE(scan.value(device+18))-0x6c;
    if(early>0x30 || late>0x30 || late<early || world>0x10 || ((early|late|world)&3))return false;
    if(scan.value(fuel+19)!=0x700+late || scan.value(record+6)!=0x1194+late ||
       scan.value(record+12)!=0x1198+late || scan.value(record+18)!=0x119c+late ||
       scan.value(record+28)!=0x11a0+late)return false;
    out={0x324+early,0x328+early,0x700+late,0x720+late,0x9f4+late,
         0xd1c+late,0xd48+late,0x1180+late,0x1194+late,0x11c8+late,world,0x20+world,0x6c+world};
    return true;
}
inline const char *memberProbe(size_t i,const Layout &layout,const char *pattern,std::string &storage) {
    const bool newer=layout.expanded();
    if(layout.action==(newer?0x328:0x324) && layout.fuel==(newer?0x708:0x700) &&
       layout.worldId==(newer?4:0))return pattern;
    auto byte=[&](size_t offset,unsigned value) {
        constexpr char hex[]="0123456789abcdef";
        if(storage.empty())storage=pattern;
        storage[3*offset]=hex[(value>>4)&15];storage[3*offset+1]=hex[value&15];
    };
    if(newer && catalog::specs[i].reference==0x3096ce)byte(70,layout.worldId);
    if(newer && catalog::specs[i].reference==0x388620)byte(75,layout.worldId);
    for(const auto &f:expanded::fields)if(f.index==i && !(newer && f.baseOnly)) {
        const auto delta=f.member==expanded::Member::Early ? layout.action-0x324 :
                         f.member==expanded::Member::Late ? layout.fuel-0x700 : layout.worldId;
        byte(f.offset,f.base+delta);
        if(f.member!=expanded::Member::World)byte(f.offset+1,(f.base+delta)>>8);
    }
    return storage.empty()?pattern:storage.c_str();
}

// Any unclassified dependency belongs to the coupled simulation. Optional
// adapters must check their own group before touching any of its addresses.
enum class Part { Core, Background, Input, CameraMotion, Preview, Receive, Clouds, Effects, Followers, Count };
inline Part part(const catalog::Spec &s) {
    using enum Part;
    switch(s.reference) {
    case 0xe2f40:case 0xe2f61:case 0xe2fa6:case 0xe2fb1:case 0xe2fc0:case 0xe2fc5:
    case 0xeba92:case 0xebab3:case 0xebb04:case 0xebb15:case 0xebe20:case 0xebe54:
    case 0xec118:case 0xec186:case 0xec250:case 0x6d87e4:case 0x6d881c:case 0x6d8b4c:
    case 0x6d8a90:case 0x6d8368:return Background;
    case 0x1506c0:case 0x13d340:case 0x140982:case 0x140972:case 0x140999:case 0x1409f3:
    case 0x151330:case 0x151a08:case 0x151a6b:case 0x151ac1:case 0x151add:case 0x13f4ac:
    case 0x150702:case 0x7b9e78:case 0x841d10:case 0x86bd9d:case 0x86bd9c:
    case 0x1400db:case 0x140dbb:case 0x140dbd:case 0x140eff:case 0x140f30:case 0x140ff0:
    case 0x841d35:case 0x926844:case 0x2a4290:case 0xd5e00:case 0x6d5e90:case 0x9b0ed4:return Input;
    case 0x841e10:case 0xdabd0:return Preview;
    case 0x82cc70:case 0x82a620:case 0xda813:case 0xda87f:case 0xda889:return Receive;
    case 0x3862ed:case 0x386462:case 0x7b9d30:return CameraMotion;
    case 0x38975a:case 0x3897ef:case 0x3897f7:case 0x2f8d3c:case 0x2f8d50:case 0x2f8d6c:
    case 0x2f8d80:case 0x2f8d94:case 0x9abbe8:case 0x9abbec:case 0x84215c:case 0x842158:
    case 0x842164:case 0x842160:case 0x7b9c7c:case 0x7b9c84:return Clouds;
    case 0x32e0e0:case 0x368c30:case 0x368fb0:return Followers;
    case 0x357da0:case 0x837f24:case 0x837f2c:case 0x837fd4:case 0x837fbc:return Core;
    case 0x34f230:return Effects;
    }
    for(auto site:catalog::sfxProcessCalls)if(s.reference==site)return Effects;
    using catalog::Kind;
    return s.kind==Kind::Name || s.kind==Kind::Table || s.kind==Kind::Method ? Followers : Core;
}
struct Point { DWORD rva=0,anchor=0; };
// Standalone timing adapters have no dependencies on actor or world fields.
template<const auto &References> struct Subset {
    HMODULE module=nullptr;
    std::array<native_binding::Point,std::size(References)> points{};
    size_t index(DWORD ref) const {
        return size_t(std::find(std::begin(References),std::end(References),ref)-std::begin(References));
    }
    unsigned char *address(DWORD ref) const {
        const auto i=index(ref);
        return i<points.size() && points[i].rva?reinterpret_cast<unsigned char *>(module)+points[i].rva:nullptr;
    }
    bool discover(HMODULE image) {
        client_detail::Image scan(image);
        return discover(image,scan);
    }
    bool discover(HMODULE image,const client_detail::Image &scan) {
        module=image;points={};
        return discover(scan,native_binding::catalog::specs,native_binding::catalog::checks) ||
               discover(scan,native_binding::expanded::specs,native_binding::expanded::checks);
    }
    bool discover(const client_detail::Image &scan,const auto &specs,const auto &checks) {
        using native_binding::catalog::Kind;
        for(size_t i=0;i<points.size();++i) {
            const auto spec=std::lower_bound(std::begin(specs),std::end(specs),References[i],
                [](const auto &s,DWORD ref) { return s.reference<ref; });
            if(spec==std::end(specs) || spec->reference!=References[i] ||
               (spec->kind!=Kind::Code && spec->kind!=Kind::Operand))return false;
            auto &p=points[i];
            const unsigned skip=prefix(size_t(spec-std::begin(specs)));
            const DWORD found=scan.find(spec->probe+3*skip);
            if(found<=skip)return false;
            p.anchor=found-skip;
            p.rva=spec->kind==Kind::Code?p.anchor+spec->offset:scan.relative(scan.value(p.anchor+spec->offset));
            constexpr DWORD access=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE|IMAGE_SCN_MEM_EXECUTE;
            if(!p.rva || !scan.section(p.rva,4,spec->access,access&~spec->access))return false;
        }
        // Retain generated operand relationships within this adapter and check the
        // remaining external dependencies at each adapter's install site.
        for(const auto &check:checks) {
            const auto source=index(specs[check.source].reference),target=index(specs[check.target].reference);
            if(source==points.size() || target==points.size())continue;
            const DWORD at=points[source].anchor+check.offset;
            const DWORD actual=check.relative?DWORD(at+4+int32_t(scan.value(at))):scan.relative(scan.value(at));
            if(actual!=points[target].rva)return false;
        }
        return true;
    }
};
struct Binding {
    HMODULE module=nullptr;
    Layout layout{};
    const catalog::Spec &spec(size_t i) const {
        return layout.expanded()?expanded::specs[i]:catalog::specs[i];
    }
    std::array<Point,std::size(catalog::specs)> points{};
    bool valid=false;
    DWORD rva(DWORD reference) const {
        if(!valid)return 0;
        auto it=std::lower_bound(std::begin(catalog::specs),std::end(catalog::specs),reference,
            [](const auto &spec,DWORD value) { return spec.reference<value; });
        return it!=std::end(catalog::specs) && it->reference==reference?points[size_t(it-std::begin(catalog::specs))].rva:0;
    }
    DWORD reference(DWORD mapped) const {
        if(!valid)return 0;
        for(size_t i=0;i<points.size();++i)if(mapped==points[i].rva)return catalog::specs[i].reference;
        return 0;
    }
    unsigned char *address(DWORD ref) const {
        const DWORD at=rva(ref);
        return at?reinterpret_cast<unsigned char *>(module)+at:nullptr;
    }
    std::array<DWORD,size_t(Part::Count)> failed{};
    bool ready(Part p) const { return valid && !failed[size_t(p)]; }
    bool complete() const { return valid && std::all_of(failed.begin(),failed.end(),[](DWORD v){return !v;}); }
    bool validate(const client_detail::Image &scan,bool refresh=false) {
        using catalog::Kind;
        if(!refresh) {
            Layout actual;
            if(!complete() || !inferLayout(scan,actual) || actual.action!=layout.action ||
               actual.fuel!=layout.fuel || actual.worldId!=layout.worldId)return false;
        }
        auto reject=[&](size_t i) {
            auto &first=failed[size_t(part(spec(i)))];
            if(!first)first=spec(i).reference;
            points[i]={};
        };
        for(size_t i=0;i<points.size();++i) {
            const auto &s=spec(i);const auto &p=points[i];
            constexpr DWORD access=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE|IMAGE_SCN_MEM_EXECUTE;
            auto matches=[&]() {
                if(!p.rva || !scan.section(p.rva,1,s.access,access&~s.access))return false;
                if(s.kind==Kind::Name) {
                    std::vector<char> name(std::strlen(s.probe)+1);
                    return scan.read(p.rva+s.offset,name.data(),name.size()) && !std::strcmp(name.data(),s.probe);
                }
                if(s.kind==Kind::Table)return scan.typeTable(points[s.source].rva)==p.rva;
                std::string adapted;
                const auto skip=prefix(i);
                if(!scan.bytes(p.anchor+skip,memberProbe(i,layout,s.probe,adapted)+3*skip))return false;
                if(s.kind==Kind::Operand)return scan.relative(scan.value(p.anchor+s.offset))==p.rva;
                if(s.kind==Kind::Method)return scan.relative(scan.value(points[s.source].rva+s.offset))==p.rva;
                if(s.kind==Kind::Offset)return p.rva==points[s.source].rva+s.offset && p.anchor==p.rva;
                return true;
            };
            if(!matches()) {
                if(!refresh)return false;
                reject(i);
            }
        }
        // Reject every dependent point, including transitive RTTI, method,
        // call and data relationships. No unresolved address is published.
        bool changed;
        do {
            changed=false;
            for(size_t i=0;i<points.size();++i) {
                const auto &s=spec(i);
                if(points[i].rva && (s.kind==Kind::Table || s.kind==Kind::Method || s.kind==Kind::Offset) &&
                   !points[s.source].rva) { reject(i);changed=true; }
            }
            for(size_t i=0;i<std::size(catalog::checks);++i) {
                const auto &check=layout.expanded()?expanded::checks[i]:catalog::checks[i];
                if(!points[check.source].rva)continue;
                const DWORD at=points[check.source].anchor+check.offset;
                const DWORD target=check.relative?DWORD(at+4+int32_t(scan.value(at))):scan.relative(scan.value(at));
                if(!target || target!=points[check.target].rva) {
                    if(!refresh)return false;
                    reject(check.source);changed=true;
                }
            }
        } while(changed);
        return !failed[size_t(Part::Core)];
    }
    bool discover(HMODULE image,const client_detail::Image &scan) {
        using catalog::Kind;
        valid=false;module=image;points={};failed={};
        if(!inferLayout(scan,layout))return false;
        for(size_t i=0;i<points.size();++i) {
            const auto &s=spec(i);auto &p=points[i];
            if(s.kind==Kind::Code || s.kind==Kind::Operand) {
                const auto skip=prefix(i);
                std::string adapted;
                const DWORD found=scan.find(memberProbe(i,layout,s.probe,adapted)+3*skip);
                if(found<=skip)continue;
                p.anchor=found-skip;
                p.rva=s.kind==Kind::Code?p.anchor+s.offset:scan.relative(scan.value(p.anchor+s.offset));
            } else if(s.kind==Kind::Name) {
                p.anchor=scan.string(s.probe);if(p.anchor<s.offset)continue;
                p.rva=p.anchor-s.offset;
            }
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Table && points[s.source].rva)points[i].rva=scan.typeTable(points[s.source].rva);
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Method && points[s.source].rva) {
                points[i].rva=scan.relative(scan.value(points[s.source].rva+s.offset));points[i].anchor=points[i].rva;
            }
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Offset && points[s.source].rva) {
                points[i].rva=points[s.source].rva+s.offset;points[i].anchor=points[i].rva;
            }
        }
        valid=validate(scan,true);return valid;
    }
};
inline Binding cached;
inline bool prepare(HMODULE module=native_patch::image()) {
    client_detail::Image scan(module);
    if(cached.module==module && cached.validate(scan))return true;
    return cached.discover(module,scan);
}
class Image {
    client_detail::Image scan_;
    HMODULE module_;
  public:
    explicit Image(HMODULE module):scan_(module),module_(module) {
        if(cached.module!=module || !cached.valid)cached.discover(module,scan_);
    }
    unsigned char *address(DWORD ref) const { return cached.module==module_?cached.address(ref):nullptr; }
    DWORD value(DWORD ref,unsigned offset=0) const { const DWORD at=cached.rva(ref);return at && offset<=19?scan_.value(at+offset):0; }
    DWORD relative(DWORD absolute) const { return cached.reference(scan_.relative(absolute)); }
    bool calls(DWORD ref,DWORD target) const {
        const DWORD at=cached.rva(ref),callee=cached.rva(target);
        return at && callee && scan_.bytes(at,"E8") && DWORD(at+5+int32_t(scan_.value(at+1)))==callee;
    }
    bool bytes(DWORD ref,const char *pattern) const {
        const DWORD at=cached.rva(ref);if(!at)return false;
        return scan_.bytes(at,pattern);
    }
};
class Set:public native_patch::Set {
    static bool relocateCall(unsigned char *code,DWORD reference,unsigned char *mapped) {
        if(code[0]!=0xe8)return true;
        int32_t before=0;std::memcpy(&before,code+1,4);
        const auto target=cached.address(DWORD(reference+5+before));if(!target)return false;
        const uint32_t after=uint32_t(reinterpret_cast<uintptr_t>(target)-reinterpret_cast<uintptr_t>(mapped)-5);
        std::memcpy(code+1,&after,4);return true;
    }
  public:
    bool call(void *address,const void *expected5,void *target) {
        if(!address || !expected5 || !target || !cached.valid)return false;
        auto *mapped=static_cast<unsigned char *>(address);const DWORD reference=cached.reference(DWORD(reinterpret_cast<uintptr_t>(mapped)-reinterpret_cast<uintptr_t>(cached.module)));
        if(!reference)return false;
        unsigned char expected[5];std::memcpy(expected,expected5,5);
        return relocateCall(expected,reference,mapped) && native_patch::Set::call(address,expected,target);
    }
    bool add(void *address,const void *expected,const void *replacement,size_t size) {
        if(!address || !expected || !replacement || !size || !cached.valid)return false;
        auto *mapped=static_cast<unsigned char *>(address);const DWORD reference=cached.reference(DWORD(reinterpret_cast<uintptr_t>(mapped)-reinterpret_cast<uintptr_t>(cached.module)));
        if(!reference)return false;
        std::vector<unsigned char> bytes(size);std::memcpy(bytes.data(),expected,size);
        for(const auto &call:catalog::calls) if(call.site>=reference && uint64_t(call.site)+5<=uint64_t(reference)+size) {
            const auto offset=call.site-reference;
            int32_t relative=0;std::memcpy(&relative,bytes.data()+offset+1,4);
            if(bytes[offset]!=0xe8 || DWORD(call.site+5+relative)!=catalog::specs[call.target].reference ||
               !relocateCall(bytes.data()+offset,call.site,mapped+offset))return false;
        }
        return native_patch::Set::add(address,bytes.data(),replacement,size);
    }
};
}

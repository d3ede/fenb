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
    bool validate(const client_detail::Image &scan) const {
        using catalog::Kind;
        if(!valid)return false;
        // These fields are read outside the patched instruction spans.
        // Confirm both the flight read/reset and the complete target record.
        const auto fuel=scan.find("83 B8 ?? 07 00 00 00 7F 1F 6A 00 6A 00 6A 00 6A 00 C7 80 ?? 07 00 00 00 00 00 00 8B CE 8B 06 6A 00 6A 18 FF 50 04");
        const auto targetRecord=scan.find("04 00 00 00 89 86 ?? 11 00 00 89 BE ?? 11 00 00 C7 86 ?? 11 00 00 00 00 00 00 C7 86 ?? 11 00 00");
        if(!fuel || !targetRecord || scan.value(fuel+2)!=layout.fuel || scan.value(fuel+19)!=layout.fuel ||
           scan.value(targetRecord+6)!=layout.target || scan.value(targetRecord+12)!=layout.target+4 ||
           scan.value(targetRecord+18)!=layout.target+8 || scan.value(targetRecord+28)!=layout.target+12)return false;
        for(size_t i=0;i<points.size();++i) {
            const auto &s=spec(i);const auto &p=points[i];
            constexpr DWORD access=IMAGE_SCN_MEM_READ|IMAGE_SCN_MEM_WRITE|IMAGE_SCN_MEM_EXECUTE;
            if(!p.rva || !scan.section(p.rva,1,s.access,access&~s.access))return false;
            if(s.kind==Kind::Name) {
                std::vector<char> name(std::strlen(s.probe)+1);
                if(!scan.read(p.rva+s.offset,name.data(),name.size()) || std::strcmp(name.data(),s.probe))return false;
            } else if(s.kind==Kind::Table) {
                if(scan.typeTable(points[s.source].rva)!=p.rva)return false;
            } else {
                const auto skip=prefix(i);
                if(!scan.bytes(p.anchor+skip,s.probe+3*skip))return false;
                if(s.kind==Kind::Operand && scan.relative(scan.value(p.anchor+s.offset))!=p.rva)return false;
                if(s.kind==Kind::Method && scan.relative(scan.value(points[s.source].rva+s.offset))!=p.rva)return false;
                if(s.kind==Kind::Offset && (p.rva!=points[s.source].rva+s.offset || p.anchor!=p.rva))return false;
            }
        }
        for(size_t i=0;i<std::size(catalog::checks);++i) {
            const auto &check=layout.expanded()?expanded::checks[i]:catalog::checks[i];
            const DWORD at=points[check.source].anchor+check.offset;
            const DWORD target=check.relative?DWORD(at+4+int32_t(scan.value(at))):scan.relative(scan.value(at));
            if(target!=points[check.target].rva)return false;
        }
        return true;
    }
    bool discover(HMODULE image,const client_detail::Image &scan) {
        using catalog::Kind;
        valid=false;module=image;points={};
        layout=scan.find("8B 88 28 03 00 00 85 C9 0F 84 ?? ?? ?? ?? 8B 49 08 8B C1 83 E0 08 81 E1 00 01 00 00 0B C1 0F 85")?Expanded:Layout{};
        for(size_t i=0;i<points.size();++i) {
            const auto &s=spec(i);auto &p=points[i];
            if(s.kind==Kind::Code || s.kind==Kind::Operand) {
                const auto skip=prefix(i);
                const DWORD found=scan.find(s.probe+3*skip);
                if(found<=skip)return false;
                p.anchor=found-skip;
                p.rva=s.kind==Kind::Code?p.anchor+s.offset:scan.relative(scan.value(p.anchor+s.offset));
            } else if(s.kind==Kind::Name) {
                p.anchor=scan.string(s.probe);if(p.anchor<s.offset)return false;
                p.rva=p.anchor-s.offset;
            }
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Table)points[i].rva=scan.typeTable(points[s.source].rva);
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Method) {
                points[i].rva=scan.relative(scan.value(points[s.source].rva+s.offset));points[i].anchor=points[i].rva;
            }
        }
        for(size_t i=0;i<points.size();++i) {
            const auto &s=catalog::specs[i];if(s.kind==Kind::Offset) {
                points[i].rva=points[s.source].rva+s.offset;points[i].anchor=points[i].rva;
            }
        }
        valid=true;valid=validate(scan);return valid;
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
    DWORD value(DWORD ref,unsigned offset=0) const { const DWORD at=cached.rva(ref);return at && offset<=7?scan_.value(at+offset):0; }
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

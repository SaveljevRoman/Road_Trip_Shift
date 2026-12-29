#pragma once
#include "native_scan.h"

namespace roadtrip {
struct BrakeSites {
    uint32_t call=0,reader=0,game_root=0;
};

inline bool resolve_brake_sites(uintptr_t base,BrakeSites &out) {
    out={};
    NativeImage image;
    if(!image.load(base))return false;

    // The wheel-force path loads a physics owner from [rdi+0x10] and
    // multiplies the wheel force by the nonnegative profile value.
    static constexpr char wheel[]=
        "48 8B 1D ?? ?? ?? ?? 48 8B F9 48 8B 49 10 48 8B F2 "
        "0F 29 74 24 50 0F 29 7C 24 40 48 8B 9B D0 04 00 00 48 8B 01 FF 90 A0 01 00 00 "
        "48 8D 0D ?? ?? ?? ?? C7 44 24 70 00 00 00 00 0F 28 F8 0F 57 F6 E8 ?? ?? ?? ?? "
        "48 8B D6 F3 0F 11 44 24 78 48 D1 EA 48 8D 8F 80 02 00 00 "
        "48 3B 51 10 0F 83 ?? ?? ?? ?? 48 8B 41 08 4C 8D 44 24 78 0F 2F C6";
    static constexpr char force[]=
        "48 8D 4C 24 70 F3 0F 10 73 48 F3 0F 59 34 90 49 0F 43 C8 "
        "80 BF 70 03 00 00 00 F3 0F 59 31 F3 0F 59 F7";
    // Bind the coefficient to the named profile option, rather than to a
    // float-shaped value at an arbitrary address.
    static constexpr char registration[]=
        "48 8D 05 ?? ?? ?? ?? BA 20 00 00 00 4C 8D 05 ?? ?? ?? ?? 4C 2B C0 "
        "66 66 0F 1F 84 00 00 00 00 00 41 0F B6 0C 00 4C 8B C8 88 08 48 FF CA 48 FF C0";
    static constexpr char actor_access[]=
        "48 B8 17 02 DA C3 0A 00 00 00 48 3B F0 74 ?? "
        "48 B8 54 A4 B2 5E 0C 00 00 00 48 3B F0 74 ??";
    InstructionPattern wheel_pattern,force_pattern,registration_pattern,actor_pattern;
    uint32_t wheel_start=0,actor_start=0,variable=0,reader=0,root=0;
    if(!wheel_pattern.parse(wheel) || !force_pattern.parse(force) || !registration_pattern.parse(registration) ||
       !actor_pattern.parse(actor_access) || !find_unique(image,wheel_pattern,wheel_start) ||
       !find_unique(image,actor_pattern,actor_start))return false;
    const uint32_t force_start=wheel_start+wheel_pattern.length;
    if(!image.contains(force_start,force_pattern.length,true) ||
       !force_pattern.matches((const unsigned char*)(base+force_start)))return false;
    constexpr unsigned variable_offset=43,call_offset=64;
    if(!relative_target(image,wheel_start+variable_offset,3,7,variable,false) ||
       !relative_target(image,wheel_start+call_offset,1,5,reader,true) ||
       !relative_target(image,wheel_start,3,7,root,false))return false;
    // This build's active actor access starts at game -> player -> actor.
    const auto actor_branch=base+actor_start+14;
    int8_t displacement;
    std::memcpy(&displacement,(void*)actor_branch,1);
    uint32_t actor_target=actor_start+15+displacement;
    static constexpr unsigned char actor_chain[]={0x48,0x8b,0x87,0xb0,0x31,0,0,0x48,0x8b,0x48,0x18,
        0xf3,0x0f,0x10,0xb1,0x30,0x07,0,0};
    if(!image.contains(actor_target,sizeof actor_chain,true) ||
       std::memcmp((void*)(base+actor_target),actor_chain,sizeof actor_chain))return false;

    bool named=false;
    for(unsigned i=0;i<image.count;++i) {
        const auto &range=image.code[i];
        if(range.size<registration_pattern.length)continue;
        const auto *first=(const unsigned char*)(base+range.rva);
        for(auto at=first;at<=first+range.size-registration_pattern.length;) {
            auto hit=(const unsigned char*)std::memchr(at,0x48,(size_t)(first+range.size-registration_pattern.length+1-at));
            if(!hit)break;
            at=hit+1;
            if(!registration_pattern.matches(hit))continue;
            const uint32_t candidate=range.rva+(uint32_t)(hit-first);
            uint32_t name_storage=0,source=0;
            if(!relative_target(image,candidate,3,7,name_storage,false) || name_storage!=variable+8 ||
               !relative_target(image,candidate+12,3,7,source,false))continue;
            if(named || std::memcmp((void*)(base+source),"g_brake_intensity",sizeof("g_brake_intensity")))return false;
            named=true;
        }
    }
    if(!named)return false;
    out={wheel_start+call_offset,reader,root};
    return true;
}
}

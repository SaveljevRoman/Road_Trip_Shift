#pragma once
#include "native_brake.h"
#include "native_hud.h"
#include "hook_memory.h"
#include "native_h.h"
#include <type_traits>
static uintptr_t base;
using Reader=float(*)(void*);
static Reader original_reader;
static Reader original_brake_reader;
static uintptr_t brake_game_root=0;
static void *adaptive_var;
static bool brake_hook_ready;
struct Patch {uint32_t rva;unsigned n;unsigned char old[8],replacement[8];bool live=false;};
static Patch patches[32];static unsigned patch_count=0,applied=0;
static roadtrip::ThunkMemory thunk_memory;
static unsigned char *&thunks=thunk_memory.data;
static Request current() {
    auto state=request.load();
    if(state!=Idle && (!power_device_active || GetTickCount64()>=power_axis_until.load())) {
        request.compare_exchange_strong(state,Idle);
        return Idle;
    }
    return state;
}
static float read_mode(void *var) {
    const float stock=original_reader(var);
    if(current()!=Power)return stock;
    return roadtrip::high_power;
}
static unsigned char *abs_jump(void *target) {
    auto p=thunk_memory.take(16);if(!p)return nullptr;
    p[0]=0x48;p[1]=0xB8;memcpy(p+2,&target,8);p[10]=0xFF;p[11]=0xE0;return p;
}
static float read_brake_intensity(void *setting,uintptr_t owner) {
    const uintptr_t target=brake_actor.load(std::memory_order_acquire);
    if(target && owner==target) {
        return brake_tenths.load(std::memory_order_relaxed)/10.f;
    }
    return original_brake_reader(setting);
}
static unsigned char *brake_reader_stub() {
    auto p=thunk_memory.take(16);if(!p)return nullptr;
    // The original reader takes RCX. Supply the wheel's owner in RDX.
    const unsigned char load_owner[]={0x48,0x8b,0x57,0x10,0x48,0xb8};
    std::memcpy(p,load_owner,sizeof load_owner);
    const auto target=(uintptr_t)&read_brake_intensity;
    std::memcpy(p+6,&target,sizeof target);
    p[14]=0xff;p[15]=0xe0;
    return p;
}
// The replaced six-byte call returns AL. ESI is the validated H gear.
// Pack both results in RAX, restoring ESI on return to the simulator.
// Win64 reserves 32 bytes of home space and aligns before the nested call.
static unsigned char *h_stub(){
    unsigned char code[]={
        0x8b,0xd6,                                 // mov edx,esi
        0x4c,0x8b,0x80,0x88,0,0,0,                // mov r8,[rax+88h]
        0x48,0x83,0xec,0x28,0x48,0xb8,           // sub rsp,40; mov rax,...
        0,0,0,0,0,0,0,0,0xff,0xd0,              // call rax
        0x48,0x83,0xc4,0x28,0x48,0x89,0xc6,     // add rsp,40; mov rsi,rax
        0x48,0xc1,0xee,0x20,0xc3                 // shr rsi,32; ret
    };
    auto address=(uintptr_t)&h_decide;
    memcpy(code+15,&address,sizeof address);
    auto p=thunk_memory.take(sizeof code);
    if(p)memcpy(p,code,sizeof code);
    return p;
}
static unsigned char *h_layout_stub(){
    // RCX is the stock setting, RDI is the H controller in this handler.
    auto p=thunk_memory.take(15);if(!p)return nullptr;
    const unsigned char code[]={0x48,0x8b,0xd7,0x48,0xb8};
    memcpy(p,code,sizeof code);
    const auto target=(uintptr_t)&h_read_layout;
    memcpy(p+5,&target,sizeof target);p[13]=0xff;p[14]=0xe0;
    return p;
}
static bool add_call(uint32_t rva,unsigned n,void *target) {
    if(!target || patch_count>=sizeof(patches)/sizeof(*patches) || n>sizeof(patches[0].old) || n<5)return false;
    Patch &p=patches[patch_count++];p.rva=rva;p.n=n;memcpy(p.old,(void*)(base+rva),n);
    memset(p.replacement,0x90,n);p.replacement[0]=0xE8;
    int64_t diff=(int64_t)(uintptr_t)target-(int64_t)(base+rva+5);
    if(diff<INT32_MIN||diff>INT32_MAX)return false;
    int32_t rel=(int32_t)diff;memcpy(p.replacement+1,&rel,4);return true;
}
// The seven stock cruise checks immediately follow reads of the adaptive mode.
// Power and Cruise both open the adaptive path. Only Power changes the
// program or the gas pedal. read_mode() checks expiry before these sites.
static bool add_cruise_compare(uint32_t rva) {
    static_assert(sizeof(request)==1 && decltype(request)::is_always_lock_free);
    auto site=reinterpret_cast<unsigned char*>(base+rva);
    static_assert(Idle==0 && Power==1 && Clutch==2 && Cruise==3);
    auto stub=thunk_memory.take(36);
    if(!stub)return false;
    auto q=stub;
    *q++=0x50; *q++=0x48; *q++=0xB8; // push rax; mov rax, &request
    uintptr_t state=(uintptr_t)&request;
    memcpy(q,&state,8);q+=8;
    *q++=0x8A; *q++=0x00;             // mov al,[rax] (one snapshot)
    *q++=0x24; *q++=1;                // and al,1
    *q++=0x3C; *q++=1;                // cmp al,1
    *q++=0x58;                        // pop rax preserves flags
    *q++=0x74; *q++=7;                // equal for either automatic request
    memcpy(q,site,7);q+=7;            // stock RCX, RAX or R14B comparison
    *q++=0xE9;
    int64_t back=(int64_t)(uintptr_t)(site+7)-(int64_t)(uintptr_t)(q+4);
    if(back<INT32_MIN || back>INT32_MAX)return false;
    int32_t rel=(int32_t)back;memcpy(q,&rel,4);
    if(!add_call(rva,7,stub))return false;
    patches[patch_count-1].replacement[0]=0xE9;
    return true;
}
static bool write_code(void *where,const void *bytes,size_t n) {
    DWORD old=0;if(!VirtualProtect(where,n,PAGE_EXECUTE_READWRITE,&old))return false;
    memcpy(where,bytes,n);FlushInstructionCache(GetCurrentProcess(),where,n);
    DWORD ignored=0;return VirtualProtect(where,n,old,&ignored)!=0;
}
static bool restore() {
    bool ok=true;
    for(unsigned i=patch_count;i>0;--i) {
        Patch &p=patches[i-1];if(!p.live)continue;
        auto site=(void*)(base+p.rva);
        if(!memcmp(site,p.old,p.n)){p.live=false;continue;}
        // Don't overwrite a site another plugin changed after installation.
        if(memcmp(site,p.replacement,p.n) || !write_code(site,p.old,p.n)){ok=false;continue;}
        p.live=false;
    }
    if(ok)applied=0;
    return ok;
}
struct HookSites {
    roadtrip::NativeSites gearbox{};
    roadtrip::BrakeSites brake{};
    uint32_t h_call=0,accessor=0,layout_call=0,layout_reader=0;
};
static bool prepare_stubs(const HookSites &sites){
    const auto &native_sites=sites.gearbox;
    const auto &brake_sites=sites.brake;
    patch_count=0;
    if(!thunk_memory.reserve_near(base+(native_sites.reader?native_sites.reads[0]:brake_sites.call))) {
        log("Cannot allocate nearby stubs; no hooks applied");return false;
    }
    roadtrip::PreparedThunks prepared(thunk_memory);
    if(native_sites.reader) {
        void *reader_thunk=abs_jump((void*)&read_mode);
        for(auto r:native_sites.reads)if(!add_call(r,5,reader_thunk))return false;
        for(auto r:native_sites.compares)if(!add_cruise_compare(r))return false;
    }
    if(brake_sites.call && !add_call(brake_sites.call,5,brake_reader_stub()))return false;
    if(sites.h_call && (!add_call(sites.h_call,6,h_stub()) || !add_call(sites.layout_call,5,h_layout_stub())))return false;
    DWORD old;if(!VirtualProtect(thunks,thunk_memory.capacity,PAGE_EXECUTE_READ,&old))return false;
    FlushInstructionCache(GetCurrentProcess(),thunks,thunk_memory.capacity);
    HMODULE pinned=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,(LPCWSTR)&read_mode,&pinned))return false;
    prepared.keep=true;
    return true;
}
static bool install_hooks(uintptr_t image=(uintptr_t)GetModuleHandleW(nullptr)) {
    if(applied){log("PREVIOUS HOOKS NOT RESTORED; no hooks");return false;}
    static HookSites installed;
    HookSites found;
    h_hook_ready=brake_hook_ready=false;h_available=0;
    const bool gears_found=roadtrip::resolve_native_sites(image,found.gearbox);
    const bool brake_found=roadtrip::resolve_brake_sites(image,found.brake);
    const bool h_found=brake_found && roadtrip::resolve_h_site(image,found.h_call,found.accessor) &&
        roadtrip::resolve_h_layout(image,found.h_call,found.layout_call,found.layout_reader);
    if(!h_found)found.h_call=found.accessor=found.layout_call=found.layout_reader=0;
    if(!gears_found)log("Gearbox instruction patterns missing or ambiguous");
    if(!brake_found)log("BRAKE_BOOST UNAVAILABLE reason=missing_or_ambiguous_signature");
    if(!gears_found && !brake_found)return false;
    if(thunk_memory.published){
        // Reinstall only an identical mapping. Never write into a published page.
        static_assert(std::has_unique_object_representations_v<HookSites>);
        if(base!=image || memcmp(&installed,&found,sizeof found))return false;
        for(unsigned i=0;i<patch_count;++i){
            const auto &p=patches[i];
            if(p.live || memcmp((const void*)(image+p.rva),p.old,p.n))return false;
        }
    }else{
        base=image;
        if(!prepare_stubs(found))return false;
        // A published stub may still be executing during shutdown or
        // validation of a subsequent init. Its dependencies are immutable.
        original_reader=gears_found?(Reader)(base+found.gearbox.reader):nullptr;
        adaptive_var=gears_found?(void*)(base+found.gearbox.variable):nullptr;
        original_brake_reader=brake_found?(Reader)(base+found.brake.reader):nullptr;
        brake_game_root=brake_found?base+found.brake.game_root:0;
        h_layout_reader=h_found?reinterpret_cast<LayoutReader>(base+found.layout_reader):nullptr;
        h_accessor=h_found?reinterpret_cast<AutoClutch>(base+found.accessor):nullptr;
        installed=found;
        thunk_memory.published=true;
    }
    for(unsigned i=0;i<patch_count;i++) {
        Patch &p=patches[i];applied=i+1;p.live=true; // include this entry in rollback even if restoring page protection fails
        if(!write_code((void*)(base+p.rva),p.replacement,p.n)){bool restored=restore();log("PATCH FAILED; rollback=%d",restored);return false;}
    }
    brake_hook_ready=brake_found;h_hook_ready=h_found;
    log("Road Trip Shift: T56 H adapter %s",h_hook_ready?"ready":"unavailable");
    log("HOOKS READY: %u sites resolved by instruction patterns; no version or EXE hash restriction",patch_count);
    if(brake_hook_ready)log("BRAKE_BOOST READY");
    return gears_found;
}
static uintptr_t player_brake_owner() {
    uintptr_t root=0,player=0,actor=0;
    if(roadtrip::hud_read(brake_game_root,&root,sizeof root) && root &&
       roadtrip::hud_read(root+0x31b0,&player,sizeof player) && player)
        roadtrip::hud_read(player+0x18,&actor,sizeof actor);
    return actor;
}

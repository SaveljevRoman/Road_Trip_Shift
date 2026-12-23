#pragma once
#include "native_scan.h"
#include <atomic>
#include <cmath>

namespace roadtrip {
// Match one stock Road Trip transmission. An H control scheme alone says
// nothing about the gearbox actually fitted to the current vehicle.
inline bool viper_t56(const scs_named_value_t *attrs){
    unsigned seen=0;
    constexpr float ratios[]={2.66f,1.78f,1.30f,1.f,.74f,.50f};
    for(auto a=attrs;a && a->name;++a){
        auto is=[&](const char *key){return !strcmp(a->name,key);};
        auto &v=a->value;
        auto number=[&](float expected){
            return v.type==SCS_VALUE_TYPE_float && std::fabs(v.value_float.value-expected)<.0001f;
        };
        auto string_is=[&](const char *s){
            return v.type==SCS_VALUE_TYPE_string && v.value_string.value && !strcmp(v.value_string.value,s);
        };
        unsigned bit=0;
        if(is("id")){
            if(!string_is("dodge.vipergts_02") && !string_is("vipergts_02") &&
               !string_is("vehicle.dodge.vipergts_02"))return false;
            bit=1;
        }else if(is("brand_id")){
            if(!string_is("dodge"))return false;
            bit=2;
        }else if(is("gears.forward") || is("gears.reverse")){
            bool forward=is("gears.forward");
            if(v.type!=SCS_VALUE_TYPE_u32 || v.value_u32.value!=(forward?6u:1u))return false;
            bit=forward?4:8;
        }else if(is("differential.ratio")){
            if(!number(3.07f))return false;
            bit=16;
        }else if(is("reverse.ratio")){
            if(a->index!=0 || !number(-2.90f))return false;
            bit=32;
        }else if(is("forward.ratio")){
            if(a->index>=6 || !number(ratios[a->index]))return false;
            bit=64u<<a->index;
        }
        if(seen&bit)return false;
        seen|=bit;
    }
    return seen==0xfff;
}

struct HLever {
    bool ready=false,engaged=false,trying=false,settle=false;
    int gear=0,tap=0,retry=0;
    uint64_t since=0,until=0;
    const char *event=nullptr;

    // In the full H simulation the lever must first leave the old gate.
    // The engine.gear channel, not the last proposal, confirms each step.
    int offer(int actual) const {return trying && actual && actual!=gear?0:gear;}
    void update(uint64_t now,bool clutch,bool up,bool lower,bool neutral,
                bool stopped,int actual,bool blocked){
        event=nullptr;settle=false;
        const bool known=actual>=-1 && actual<=6;
        if(stopped || (!trying && actual!=0))retry=0;
        if(trying){
            if(actual==gear){
                event="accepted";retry=0;trying=false;
            }else if(clutch || now>=until || !known || (gear<0 && !stopped)){
                // Do not complete an old request on a later clutch press.
                // Let the same native path clear its mismatch signal once
                // with the actual gear before returning to the user's layout.
                gear=known?actual:0;trying=false;settle=known;event="miss";
            }
        }
        if(clutch && !engaged){
            gear=known?actual:0;
            engaged=true;
        }
        const int count=int(up)+int(lower)+int(neutral);
        const bool edge=ready;
        ready=!count;
        if(blocked || count>1){tap=0;return;}
        int step=0;
        if(tap){
            // Short Shift/Ctrl is committed on release, so a shortcut, chord
            // or held key cannot shift. Alt may follow the key by one frame.
            if(now-since<=450 && (!count || (tap>0?up:lower))){
                if(count && !clutch)return;
                if(count || !clutch)step=tap;
            }
            tap=0;
        }
        if(edge && count){
            step=up?1:lower?-1:0;
            if(!clutch && !neutral){
                tap=step;since=now;return;
            }
        }else if(!step)return;
        if(!clutch && (!known || (trying && !neutral)))return;
        int from=clutch?gear:actual;
        if(!from && retry && !stopped)from=retry;
        if(step>0 && (from>=6 || (from==0 && actual<0 && !stopped)))return;
        if(step<0 && (from<0 || (from==0 && !stopped)))return;
        const int next=step?from+step:0;
        retry=0;
        engaged=true;gear=next;trying=false;
        if(!clutch && next!=actual){
            if(next>0 && from>0)retry=from;
            trying=true;until=now+450;event="attempt";
        }
    }
};

// The H input handler computes automatic clutch from an empty j_clutch
// every tick. Match that handler and its tail jump into slot evaluation.
// The latter validates a candidate in ESI before calling is_automatic_clutch.
inline bool resolve_h_site(uintptr_t base,uint32_t &out,uint32_t &accessor){
    out=accessor=0;
    NativeImage image;
    InstructionPattern input,slot,decision,getter;
    if(!image.load(base) || !getter.parse("0F B6 81 DC 00 00 00 C3") ||
       !input.parse("40 53 48 83 EC 50 83 79 78 02 48 8B D9 0F 29 74 24 40 0F 28 F3 75 70 "
                    "48 8B 15 ?? ?? ?? ?? 48 8B 05 ?? ?? ?? ?? 4C 8D 04 C2 49 3B D0 74 15 48 8B 05 ?? ?? ?? ??") ||
       !slot.parse("32 C0 48 8B CB 88 83 DC 00 00 00 E8 ?? ?? ?? ?? 48 8B CB 48 89 83 E8 00 00 00 "
                   "E8 ?? ?? ?? ?? F3 0F 10 94 24 80 00 00 00 0F 28 CE 48 8B CB 0F 28 74 24 40 48 83 C4 50 5B E9 ?? ?? ?? ??") ||
       !decision.parse("4C 8D B7 80 00 00 00 49 3B 56 10 0F 83 ?? ?? ?? ?? 49 8B 46 08 48 8B CF "
                       "48 89 B4 24 E8 00 00 00 8B 34 90 E8 ?? ?? ?? ?? 3B F0 7F 16 48 8B CF E8 ?? ?? ?? ?? "
                       "F7 D8 3B F0 7C 08 81 FE FF FF FF 7F 75 02 8B F5 48 8B 07 48 8B CF "
                       "FF 90 88 00 00 00 84 C0 74 17 89 B7 E0 00 00 00 3B F5"))return false;
    uint32_t entry=0,token=0,body=0,check=0;
    if(!find_unique(image,input,entry) || !find_unique(image,getter,accessor) ||
       !relative_target(image,entry+input.length-7,3,7,token,false) ||
       !image.contains(entry+0x87,slot.length,true) ||
       !slot.matches((const unsigned char*)(base+entry+0x87)) ||
       !relative_target(image,entry+0x87+slot.length-5,1,5,body,true) ||
       !find_unique(image,decision,check) || check!=body+0x65)return false;
    uint64_t name=0;std::memcpy(&name,(void*)(base+token),8);
    if(name!=0x1e9314482e6ULL)return false; // SCS token j_clutch
    out=check+0x4a;
    return true;
}

// The regular layout requires full clutch for a change. The simulator also
// has a path for releasing load, matching shaft speeds and gear grinding.
// Validate two reads of the same layout variable inside the same H handler.
inline bool resolve_h_layout(uintptr_t base,uint32_t gate,uint32_t &call,uint32_t &reader){
    call=reader=0;
    NativeImage image;
    InstructionPattern choice,other;
    if(!image.load(base) ||
       !choice.parse("C7 47 18 03 00 00 00 48 8D 0D ?? ?? ?? ?? 48 89 9C 24 E0 00 00 00 "
                     "E8 ?? ?? ?? ?? 48 8B 4F 10 48 8B 89 38 10 00 00 83 F8 02 0F 85 ?? ?? ?? ?? "
                     "E8 ?? ?? ?? ?? 83 7F 78 00 74 13") ||
       !other.parse("48 8D 0D ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 F8 02 7D 1A 48 8B CF "
                    "E8 ?? ?? ?? ?? F3 0F 11 47 38 89 AF D0 00 00 00"))return false;
    uint32_t first=0,second=0,a=0,b=0,r=0,s=0;
    if(!find_unique(image,other,first) || !find_unique(image,choice,second) ||
       first!=gate+0xf6 || second!=gate+0x2a6 ||
       !relative_target(image,first,3,7,a,false) || !relative_target(image,second+7,3,7,b,false) ||
       !relative_target(image,first+7,1,5,r,true) || !relative_target(image,second+22,1,5,s,true) ||
       a!=b || r!=s)return false;
    call=second+22;reader=r;
    return true;
}
}

// The SDK callback publishes a short-lived lever selection for one player.
// A physical handle, assigned pedal or any other vehicle keeps the stock path.
static bool h_hook_ready=false,h_mode=false,t56=false;
static roadtrip::HLever lever;
static uintptr_t t56_actor=0;
static std::atomic<bool> h_applied{},h_trying{};
static std::atomic<uintptr_t> h_trial_box{};
static std::atomic<const char*> h_reason{"waiting"};
static std::atomic<uintptr_t> h_available{},h_owner{};
// The menu can poll the native H slot before SDK input is reactivated.
// Only the exact box and actor that accepted the last gear may see it.
static std::atomic<uintptr_t> h_applied_box{};
struct MenuSlot {
    std::atomic<uintptr_t> box{},actor{};
    std::atomic<ULONGLONG> until{};
};
static MenuSlot menu_slot;
static std::atomic<int> h_gear{};
static std::atomic<ULONGLONG> h_until{};
static void release_h(){
    h_owner=0;h_until=0;h_applied=false;h_trying=false;h_trial_box=0;lever={};
}
// No change to the profile variable. Only the exact box which has just
// accepted a virtual lever proposal can enter the full H path for a tap.
using LayoutReader=int(*)(void*);
static LayoutReader h_layout_reader=nullptr;
static int h_read_layout(void *setting,uintptr_t box){
    if(box && h_trial_box==box && h_trying && power_device_active &&
       GetTickCount64()<h_until.load())return 2;
    return h_layout_reader(setting);
}
using AutoClutch=unsigned char(*)(void*);
static AutoClutch h_accessor=nullptr;
static uint64_t h_decide(void *box,int stock,AutoClutch original){
    const auto automatic=original(box);
    const auto unchanged=(uint64_t(uint32_t(stock))<<32)|automatic;
    h_applied=false;h_trial_box=0;
    if(original!=h_accessor){
        menu_slot.box=0;h_available=0;h_reason="unknown-handler";return unchanged;
    }
    auto p=static_cast<unsigned char*>(box);
    uintptr_t actor=0,handle=0;
    int mode=0;
    memcpy(&actor,p+0x10,sizeof actor);
    memcpy(&mode,p+0x78,sizeof mode);
    memcpy(&handle,p+0xe8,sizeof handle);
    const bool available=automatic==1 && mode==2 && !handle && !stock && actor;
    h_reason=mode!=2?"layout":automatic!=1?"pedal-bound":handle || stock?"hardware-gear":"waiting";
    h_available=available?actor:0;
    const auto parked=menu_slot.box.load();
    if(parked && (!available || parked!=(uintptr_t)box || menu_slot.actor!=actor)){
        // A real slot/pedal or a new box immediately invalidates the handoff.
        menu_slot.box=0;h_owner=0;return unchanged;
    }
    if(available && h_owner.load()==actor && power_device_active && GetTickCount64()<h_until.load()){
        int gear=h_gear.load();
        if(gear>=-1 && gear<=6){
            // The simulator will consume the actual SDK pedal and run its
            // own synchro and torque model. No force, RPM or gear writes.
            p[0xdc]=0;h_applied_box.store((uintptr_t)box,std::memory_order_relaxed);h_applied=true;
            if(h_trying)h_trial_box=(uintptr_t)box;
            return uint64_t(uint32_t(gear))<<32;
        }
    }
    if(parked && GetTickCount64()<menu_slot.until.load()){
        // Preserve the mechanical position only. Keep the game's clutch
        // decision intact and never publish an active pedal or a shift.
        return (uint64_t(uint32_t(h_gear.load()))<<32)|automatic;
    }
    return unchanged;
}

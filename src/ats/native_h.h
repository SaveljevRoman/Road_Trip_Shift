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
    bool ready=false,engaged=false;
    int gear=0;
    void update(bool clutch,bool up,bool lower,bool neutral,bool stopped,int actual){
        if(clutch && !engaged){
            gear=actual>=-1 && actual<=6?actual:0;
            engaged=true;
        }
        bool edge=ready;
        ready=!up && !lower && !neutral;
        if(!clutch || !edge || int(up)+int(lower)+int(neutral)!=1)return;
        if(neutral)gear=0;
        else if(up && gear<6 && (gear!=0 || actual>=0 || stopped))++gear;
        else if(lower && (gear>0 || (gear==0 && stopped)))--gear;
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
}

// The SDK callback publishes a short-lived lever selection for one player.
// A physical handle, assigned pedal or any other vehicle keeps the stock path.
static bool h_hook_ready=false,h_mode=false,t56=false;
static roadtrip::HLever lever;
static uintptr_t t56_actor=0;
static std::atomic<bool> h_applied{};
static std::atomic<const char*> h_reason{"waiting"};
static std::atomic<uintptr_t> h_available{},h_owner{};
static std::atomic<int> h_gear{};
static std::atomic<ULONGLONG> h_until{};
static void release_h(){
    h_owner=0;h_until=0;h_applied=false;lever={};
}
using AutoClutch=unsigned char(*)(void*);
static AutoClutch h_accessor=nullptr;
static uint64_t h_decide(void *box,int stock,AutoClutch original){
    const auto automatic=original(box);
    const auto unchanged=(uint64_t(uint32_t(stock))<<32)|automatic;
    h_applied=false;
    if(original!=h_accessor){
        h_available=0;h_reason="unknown-handler";return unchanged;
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
    if(available && h_owner.load()==actor && power_device_active && GetTickCount64()<h_until.load()){
        int gear=h_gear.load();
        if(gear>=-1 && gear<=6){
            // The simulator will consume the actual SDK pedal and run its
            // own synchro and torque model. No force, RPM or gear writes.
            p[0xdc]=0;h_applied=true;
            return uint64_t(uint32_t(gear))<<32;
        }
    }
    return unchanged;
}

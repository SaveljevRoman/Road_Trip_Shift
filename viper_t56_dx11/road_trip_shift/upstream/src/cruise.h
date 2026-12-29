#pragma once
#include "controls.h"
#include <cstring>

namespace roadtrip {
// Telemetry config is delivered on vehicle changes, never parsed per tick.
// The adaptive gate also works with missing or unusually large ratio sets.
struct Drivetrain {
    static constexpr unsigned capacity=256;
    unsigned count=0;
    float ratio[capacity]{},limit=0,idle=0;
    float candidate=0;
    uint64_t since=0,last=0;

    void configure(const scs_named_value_t *attrs){
        *this={};
        unsigned n=0;
        for(auto a=attrs;a && a->name;++a){
            auto &v=a->value;
            if(!strcmp(a->name,"gears.forward")){
                if(count || v.type!=SCS_VALUE_TYPE_u32 || !v.value_u32.value ||
                   v.value_u32.value>capacity){count=0;return;}
                count=v.value_u32.value;
            }else if(!strcmp(a->name,"rpm.limit") || !strcmp(a->name,"forward.ratio")){
                if(v.type!=SCS_VALUE_TYPE_float || !(v.value_float.value>0) ||
                   !std::isfinite(v.value_float.value)){count=0;return;}
                if(!strcmp(a->name,"rpm.limit")){
                    if(limit){count=0;return;}
                    limit=v.value_float.value;
                }else{
                    if(a->index>=capacity || ratio[a->index]){count=0;return;}
                    ratio[a->index]=v.value_float.value;++n;
                }
            }
        }
        if(!limit || count!=n){count=0;return;}
        for(unsigned i=0;i<count;++i)
            if(!ratio[i] || (i && ratio[i]>=ratio[i-1])){count=0;return;}
    }
    void observe_idle(uint64_t now,float rpm,bool stopped){
        if(!stopped || !count || !(rpm>0 && rpm<limit*.5f)){candidate=0;return;}
        if(!candidate || now<last || now-last>=250 || std::fabs(rpm-candidate)>.035f*candidate){
            since=now;candidate=rpm;
        }else if(now-since>=600){
            idle=std::max(candidate,rpm);candidate=rpm;since=now;
        }
        last=now;
    }
};

struct CruiseSample {
    float speed,target,mode,rpm;
    int gear,load,open; // actual forward gear, effective throttle and clutch in %
};

struct CruiseLogic {
    float target=0,mode=0,peak_speed=0,rev_per_speed=0;
    uint64_t last=0,since=0,issued=0;
    int gear=0,tried=0,owned=0,hint=0,lightest=0;
    bool active=false,waiting=false;

    // Only an actual SDK rising edge starts a confirmation window.
    void sent(uint64_t now){
        if(hint>0){tried=gear;issued=now;waiting=true;}
        else {owned=0;waiting=false;}
        since=0;hint=0;
    }
    bool update(uint64_t now,const CruiseSample &s,const Drivetrain &car,bool eligible,bool hints){
        const bool economy=std::fabs(s.mode-economy_mode)<.001f;
        const bool normal=std::fabs(s.mode-3.f)<.001f;
        const bool power=std::fabs(s.mode-high_power)<.001f;
        if(!eligible || !(economy || normal || power) || !(s.speed>0 && s.target>0) ||
           !std::isfinite(s.speed) || !std::isfinite(s.target) || s.gear<0){
            *this={};return false;
        }
        if(target!=s.target || mode!=s.mode || now<last || now-last>=250)*this={};
        target=s.target;mode=s.mode;last=now;hint=0;
        if(std::fabs(s.speed-target)>target*(active?.0800001f:.0700001f)){
            *this={};return false;
        }
        if(waiting && now-issued>1500)waiting=false;
        // A brief trip through neutral is possible during a real shift. No
        // signal in N, but allow a pending hint to receive its confirmation.
        if(!s.gear){
            if(!waiting)owned=gear=0;
            active=false;since=0;return false;
        }
        active=true;
        if(s.gear!=gear){gear=s.gear;owned=0;since=0;}
        if(!hints || !car.idle || unsigned(gear)>car.count || !(s.rpm>0 && s.rpm<car.limit) ||
           s.load<0 || s.load>100 || s.open<0){
            waiting=false;owned=0;since=0;return true;
        }
        if(waiting && gear!=tried){
            waiting=false;
            if(gear>tried)owned=gear;
        }
        if(s.open>2 || s.load==0){since=0;return true;}
        // Recovery is limited to the confirmed gear after our own request.
        if(owned && s.rpm<2.f*car.idle && gear>1){
            if(s.rpm*car.ratio[gear-2]/car.ratio[gear-1]<.9f*car.limit)hint=-1;
            since=0;return true;
        }
        if(waiting || gear<=tried || unsigned(gear)>=car.count || std::fabs(s.speed-target)>.01f*target){
            since=0;return true;
        }
        const float k=car.ratio[gear]/car.ratio[gear-1];
        // At equal engine torque a taller ratio needs roughly load/k.
        // Leave headroom for torque variation, converter slip and grade.
        if(!(k>0 && k<1 && s.rpm*k*.95f>2.f*car.idle &&
             s.load<=k*(economy?65.f:normal?60.f:55.f))){
            since=0;return true;
        }
        const float revs=s.rpm/s.speed;
        if(!since || s.speed<peak_speed-.15f || s.load>lightest+12 ||
           std::fabs(revs-rev_per_speed)>.025f*rev_per_speed){
            since=now;peak_speed=s.speed;lightest=s.load;rev_per_speed=revs;
        }
        peak_speed=std::max(peak_speed,s.speed);
        lightest=std::min(lightest,s.load);
        if(now-since>=2000)hint=1;
        return true;
    }
};
}

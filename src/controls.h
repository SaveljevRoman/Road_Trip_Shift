#pragma once
#include <cstdint>

namespace roadtrip {
constexpr float economy_mode=10.f,high_power=1.6667f;

struct Shortcut {
    bool ready=false;
    bool press(bool ctrl,bool held){
        bool fire=ready && ctrl && held;
        ready=!held;
        return fire;
    }
};

struct DoubleBrake {
    bool released=false,boost=false,pending=false;
    uint64_t first=0;
    bool update(uint64_t now,bool held,bool valid,unsigned interval){
        if(!valid){*this={};return false;}
        if(pending && now-first>interval)pending=false;
        if(!held){released=true;boost=false;return false;}
        if(released){
            released=false;
            boost=pending;
            pending=!boost;
            first=now;
        }
        return boost;
    }
};

// Shape only the falling edge of a keyboard clutch for low-speed starts.
// The Viper's H input maps a 90% axis value to full disengagement.
// Never synthesize throttle, restart the engine or select another gear.
struct LaunchClutch {
    bool held=false,finishing=false;
    int gear=0;
    float percent=0;
    uint64_t start=0,last=0;

    int update(uint64_t now,bool pressed,bool gas,int selected,int actual,
               float speed_mps,float rpm){
        if(pressed){
            *this={};held=true;return 100;
        }
        if(!held && !gear)return 0;
        if((selected!=1 && selected!=-1) || actual!=selected || !(rpm>0) || !(speed_mps>=0)){
            *this={};return 0;
        }
        if(held){
            held=false;
            if(!gas || speed_mps>=5)return 0;
            gear=selected;start=last=now;percent=90;
        }
        if(gear!=selected || now<last || now-last>=250 || now-start>=3000){
            *this={};return 0;
        }
        const float dt=float(now-last)*.001f;
        last=now;
        if(!gas || speed_mps>=5 || now-start>=2350)finishing=true;
        if(finishing)percent-=180.f*dt;
        else if(rpm<1200)percent+=40.f*dt;
        else percent-=(rpm<1700?8.f:rpm<3000?16.f:27.f)*dt;
        if(percent>90)percent=90;
        if(percent<.5f){*this={};return 0;}
        return int(percent+.5f);
    }
};

struct Controls {
    DoubleBrake brake;
    LaunchClutch launch;
    bool armed=false,clutch_armed=false;
    bool clutch(bool manual,bool held,bool valid){
        if(!manual || !valid){clutch_armed=false;return false;}
        if(!held)clutch_armed=true;
        return held && clutch_armed;
    }
    bool kickdown(bool automatic,bool modifier,bool gas,bool valid){
        if(!automatic){armed=false;return false;}
        if(!modifier)armed=true;
        return armed && modifier && gas && valid;
    }
};
}

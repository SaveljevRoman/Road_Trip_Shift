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

// The H gearbox maps the first 10% of return travel to a fully open
// clutch. Ease through that free travel, then progressively transmit torque.
// Only the pedal signal changes. A new press always cancels the release.
struct ClutchRelease {
    bool held=false,launch=false;
    int gear=0;
    float progress=0;
    uint64_t start=0,last=0;
    static float ease(float t){return t*t*(3.f-2.f*t);}

    int update(uint64_t now,bool pressed,bool gas,int selected,int actual,
               float speed_mps,float rpm){
        if(pressed){
            *this={};held=true;return 100;
        }
        if(!held && !gear)return 0;
        if(held){
            held=false;
            if(!selected || rpm==0)return 0;
            gear=selected;start=last=now;
            launch=(gear==1 || gear==-1) && speed_mps>=0 && speed_mps<5;
        }
        if(gear!=selected || now<last || now-last>=250 || now-start>=3000){
            *this={};return 0;
        }
        // Gear telemetry can lag the lever by a few frames. Keep the pedal
        // down briefly while the new gear settles, even if W is released.
        constexpr uint64_t travel=140;
        const auto elapsed=now-start;
        if(elapsed<travel){
            last=now;
            return int(100.5f-10.f*ease(float(elapsed)/travel));
        }
        const float ms=float(now-(last<start+travel?start+travel:last));
        last=now;
        if(elapsed<260 && actual!=gear && progress==0)return 90;

        // Once rolling, finish from the current position. Never restart
        // the curve when crossing the threshold or lifting off the gas.
        if(speed_mps>=5 || elapsed>=2050)launch=false;
        if(launch && gas && rpm>0 && rpm<1200){
            // Ease back towards the bite point if the engine bogs down.
            if(progress>.10f){
                progress-=ms/2400.f;
                if(progress<.10f)progress=.10f;
            }else{
                progress+=ms/1550.f;
                if(progress>.10f)progress=.10f;
            }
        }else{
            const float duration=!launch?640.f:gas && rpm>=3000?1250.f:1550.f;
            progress+=ms/duration;
        }
        if(progress>=1.f){*this={};return 0;}
        const int axis=int(.5f+90.f*(1.f-ease(progress)));
        if(axis==0)*this={};
        return axis;
    }
};

struct Controls {
    DoubleBrake brake;
    ClutchRelease release;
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

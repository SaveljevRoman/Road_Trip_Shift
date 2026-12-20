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

struct Controls {
    DoubleBrake brake;
    bool armed=false;
    bool kickdown(bool automatic,bool modifier,bool gas,bool valid){
        if(!automatic){armed=false;return false;}
        if(!modifier)armed=true;
        return armed && modifier && gas && valid;
    }
};
}

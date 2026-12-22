#pragma once
#include <cstdint>
#include <algorithm>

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
constexpr int min_launch_ms=650,default_launch_ms=950,max_launch_ms=1500,launch_step_ms=50;
struct ClutchRelease {
    enum class Shift {None,Waiting,Returning};
    Shift shift=Shift::None;
    bool held=false,launch=false;
    int gear=0;
    float progress=0,last_rpm=-1,falling=0;
    const char *phase="idle";
    uint64_t start=0,last=0;
    static float ease(float t){return t*t*(3.f-2.f*t);}

    int update(uint64_t now,bool pressed,bool gas,int selected,int actual,
               float speed_mps,float rpm,int launch_ms){
        if(pressed){
            *this={};held=true;phase="pressed";return 100;
        }
        if(!held && !gear)return 0;
        if(held){
            held=false;phase="idle";
            if(!selected || rpm==0)return 0;
            phase="release";
            gear=selected;start=last=now;
            launch=(gear==1 || gear==-1) && speed_mps>=0 && speed_mps<5;
            // Choose once at button-up. Neither W nor a speed change should
            // restart the release or turn a launch into a rolling shift.
            if(gear>0 && !launch && speed_mps>=.01f)
                shift=actual==gear?Shift::Returning:Shift::Waiting;
        }
        // A bare lever tap during return travel must not drop the pedal.
        // Keep the original curve until completion, re-press or a reset.
        if(now<last || now-last>=250 || now-start>=3000){
            *this={};return 0;
        }
        const auto elapsed=now-start;
        if(shift==Shift::Waiting){
            last=now;
            if(actual!=gear && elapsed<260){phase="wait-gear";return 100;}
            shift=Shift::Returning;
        }
        if(shift==Shift::Returning){
            // Pass through the free travel and bite in one continuous stroke.
            // Start the stroke on confirmation even if the SDK was late.
            constexpr float shift_ms=180.f;
            progress+=float(now-last)/shift_ms;
            last=now;phase="shift";
            const int axis=progress<1.f?int(100.5f-100.f*ease(progress)):0;
            if(!axis)*this={};
            return axis;
        }
        if(launch && gear==1){
            if(actual!=1 && elapsed<180){
                last=now;phase="wait-gear";return 100;
            }
            // In ATS the effective clutch is fully engaged at 10% input.
            // Move quickly to 32%, then meter torque through 32..10%.
            constexpr float approach=220.f,tail=100.f;
            const float contact=float(launch_ms)-tail;
            const float span=contact-approach;
            float ms=float(now-last);
            last=now;
            if(ms>0 && rpm>=0 && last_rpm>=0){
                const float fall=std::max(0.f,(last_rpm-rpm)*1000.f/ms);
                falling+=(fall-falling)*std::min(ms/80.f,1.f);
            }
            last_rpm=rpm;
            if(progress<approach){
                progress+=ms;
                phase="approach";
                if(progress<=approach)return int(100.5f-68.f*ease(progress/approach));
                ms=progress-approach;progress=approach;
            }
            phase="bite";
            if(progress<contact && gas && rpm>0 && speed_mps>=0 && speed_mps<4 &&
               elapsed<uint64_t(launch_ms+350)){
                // React before the low-RPM threshold: the SDK and the
                // effective clutch trailed the command by several frames.
                const float limit=approach+span*(.55f+.45f*speed_mps/4.f);
                if(rpm<1250 || (rpm<2200 && falling>3000)){
                    phase="recover";
                    progress=std::max(approach,progress-ms*span/380.f);
                }else if(rpm>=1800)progress+=ms;
                else if(progress<limit)progress=std::min(limit,progress+ms);
                else phase="hold-bite";
            }else progress+=ms;
            if(progress>=float(launch_ms)){*this={};return 0;}
            if(progress<contact)return int(32.5f-22.f*(progress-approach)/span);
            phase="finish";
            return int(10.5f-10.f*(progress-contact)/tail);
        }
        // Gear telemetry can lag the lever by a few frames. Keep the pedal
        // down briefly while the new gear settles, even if W is released.
        constexpr uint64_t travel=140;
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

// A deliberate long press with a stopped engine, confirmed gear and
// fully open clutch. Never use the engine toggle or change the lever.
struct InGearStart {
    enum Signal {None=0,IgnitionOn=2,Starter=3};
    bool ready=false,power_sent=false;
    int gear=0;
    uint64_t since=0,issued=0;
    Signal pulse=None;
    Signal update(uint64_t now,bool key,int selected,bool valid,bool fully_open,int electric,int sent){
        if(!key){*this={};ready=true;return None;}
        if(ready){ready=false;since=now;gear=selected;}
        if(!valid || !gear || gear!=selected || electric<0 || now-since>1400){
            gear=0;pulse=None;return None;
        }
        // Allow a few frames for SDK input and effective clutch to agree.
        if(!fully_open){
            if(now-since>=180){gear=0;pulse=None;}
            return None;
        }
        // Input polling and telemetry frames are independent. Keep one
        // rising edge for at least 100 ms, up to 300 ms if polling is late.
        if(pulse!=None){
            const auto dt=now-issued;
            const bool done=pulse==IgnitionOn?electric==1:electric==0;
            if(!done && dt<300 && (dt<100 || sent!=pulse))return pulse;
            const bool cranked=pulse==Starter;
            pulse=None;
            if(cranked){gear=0;return None;}
        }
        if(!electric && !power_sent && now-since>=550){
            power_sent=true;issued=now;pulse=IgnitionOn;
        }else if(electric && now-since>=750){
            issued=now;pulse=Starter;
        }
        return pulse;
    }
};

struct Controls {
    InGearStart ignition;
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

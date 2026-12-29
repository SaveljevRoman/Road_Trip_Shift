#pragma once
#include <cstdint>
#include <cmath>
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

// Viper T56, first gear only. 0.4.24 trial 27 with the pedal fully
// released gave 67.3-67.5 engine rpm per km/h on the stock tyres.
constexpr int min_drop_rpm=40,default_drop_rpm=80,max_drop_rpm=120,drop_step_rpm=10;
struct FirstGear {
    float idle=850.f,axis=100.f,previous=-1.f,falling=0,trim=0;
    bool finishing=false;

    int balance(float ms,float rpm,float speed,int throttle,int drop,const char *&phase){
        const float floor=std::max(700.f,idle-drop);
        const float shaft=std::max(0.f,speed)*243.f;
        const float slip=rpm-shaft;
        // A rolling car can carry the engine once speeds agree. Never
        // reopen the pedal on braking after this point. Rollback cannot
        // qualify as forward synchronisation.
        if((shaft>=floor-40.f && slip<=65.f) || shaft>=floor+250.f)finishing=true;
        float goal=0;
        if(!finishing){
            if(ms>0 && previous>=0){
                const float fall=std::max(0.f,(previous-rpm)*1000.f/ms);
                falling+=(fall-falling)*std::min(ms/60.f,1.f);
            }
            if(ms>0 || previous<0)previous=rpm;

            // At idle start near light contact, then find the load the
            // engine can carry. The offset adapts even at zero throttle.
            // Throttle here is a measured input, never a request for gas.
            const float load=std::min(1.f,throttle/50.f);
            const float error=floor+600.f*load-rpm;
            const float predicted=error+std::min(800.f,.105f*falling);
            if(axis<=64.f)
                trim=std::clamp(trim+(1.f-load)*std::clamp(error,-140.f,140.f)*ms*.000055f,-12.f,12.f);
            const float contact=58.f-21.f*load-.22f*std::max(0,throttle-50);
            goal=std::clamp(contact+(1.f-load)*trim+predicted*(.026f-.0175f*load),18.f,78.f);
            goal*=std::clamp((floor+250.f-shaft)/300.f,0.f,1.f);
            phase=axis>65.f?"approach":goal>axis+.5f?"recover":"balance";
        }else phase="finish";

        // Limit pedal velocity, never force engagement at a deadline.
        const float closing=finishing?.27f:axis>64.f?.395f:.14f;
        axis=std::clamp(goal,axis-ms*closing,axis+ms*.17f);
        return int(axis+.5f);
    }
};
struct ClutchRelease {
    enum class Shift {None,Waiting,Returning};
    Shift shift=Shift::None;
    bool held=false,launch=false;
    int gear=0;
    FirstGear first;
    float progress=0;
    const char *phase="idle";
    uint64_t start=0,last=0;
    static float ease(float t){return t*t*(3.f-2.f*t);}

    int press(){
        if(!held){*this={};held=true;phase="pressed";}
        return 100;
    }
    int update(uint64_t now,bool pressed,bool gas,int selected,int actual,
               float velocity,float rpm,int drop_rpm,int throttle){
        const float speed_mps=std::isfinite(velocity)?std::fabs(velocity):-1.f;
        if(pressed){
            press();
            if(!gas && rpm>=750 && rpm<=1150 && speed_mps>=0 && speed_mps<5)
                first.idle=rpm;
            return 100;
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
        if(launch && gear==1){
            if(now<last || rpm<=0 || speed_mps<0 || actual<-1 || actual>6){
                *this={};return 0;
            }
            const float ms=std::min(50.f,float(now-last));
            last=now;
            if(actual!=1){
                if(first.previous<0 && selected==1){phase="wait-gear";return 100;}
                *this={};return 0;
            }
            const int axis=first.balance(ms,rpm,velocity,throttle,drop_rpm,phase);
            if(!axis)*this={};
            return axis;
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

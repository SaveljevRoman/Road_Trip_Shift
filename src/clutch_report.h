#pragma once
#include "ats/binding_worker.h"
#include <climits>
#include <cmath>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>

namespace roadtrip {
struct PedalSample {
    uint64_t sim_us=0;
    float accel_z=NAN;
    int throttle=-1,effective=-1,brake=-1,running=-1,parking=-1,electric=-1;
};

// Limited to clutch and lever attempts. Never record keyboard events.
struct SnapshotLog {
    struct File {
        std::wstring path;
        SRWLOCK lock=SRWLOCK_INIT;
        std::string pending;
    };
    using Target=std::shared_ptr<File>;
    Target file;
    ReadWorker<Target,bool> writer;
    std::deque<std::string> attempts;
    std::string header;
    static bool flush(Target &target){
        std::string data;
        AcquireSRWLockExclusive(&target->lock);
        data.swap(target->pending);
        ReleaseSRWLockExclusive(&target->lock);
        if(data.empty())return true;
        auto temp=target->path+L".tmp";
        FILE *out=_wfopen(temp.c_str(),L"wb");
        if(!out)return false;
        auto n=fwrite(data.data(),1,data.size(),out);
        const bool closed=fclose(out)==0;
        if(closed && n==data.size() && MoveFileExW(temp.c_str(),target->path.c_str(),MOVEFILE_REPLACE_EXISTING))
            return true;
        DeleteFileW(temp.c_str());
        return false;
    }
    void publish(){
        size_t bytes=header.size();
        for(const auto &attempt:attempts)bytes+=attempt.size();
        std::string data;
        data.reserve(bytes);
        data+=header;
        for(const auto &attempt:attempts)data+=attempt;
        AcquireSRWLockExclusive(&file->lock);
        data.swap(file->pending);
        ReleaseSRWLockExclusive(&file->lock);
        writer.request();
    }
    bool connect(const std::wstring &path){
        file=std::make_shared<File>();file->path=path;
        if(!writer.start(file,flush)){file.reset();return false;}
        attempts.clear();return true;
    }
    void close(){
        if(!file)return;
        if(writer.stop(2000))flush(file);
        file.reset();
    }
};

struct CruiseInputs {
    float target=-1,effective_brake=-1;
    int motor=-1,retarder=-1;
};

struct ClutchReport:SnapshotLog {
    float previous_target=-1;
    int previous_gear=INT_MIN;
    ULONGLONG previous_time=0;
    ULONGLONG start=0,after=0;
    unsigned step=0;
    bool held=false;
    int last_engine=-1,last_power=-1;

    bool open(const std::wstring &path,const char *version){
        if(!connect(path))return false;
        held=false;after=0;previous_time=0;
        header=std::string("Road Trip Shift ")+version+
            " | clutch check | -1 = no signal, ? = unavailable\n"
            "ms event mode device armed request sdk input_pct effective_pct gear rpm kmh h_state lever applied model "
            "target_pct sent_pct throttle_pct effective_throttle_pct brake_pct engine_on parking electric_on ignition_request ignition_sdk "
            "cc_prev_kmh cc_kmh effective_brake_pct motor_brake retarder\n";
        publish();
        return true;
    }
    void cancel(){
        previous_time=0;
        if(!file || (!held && !after))return;
        attempts.back()+="reset\n";
        held=false;after=0;publish();
    }
    void sample(ULONGLONG now,bool pressed,const char *mode,bool active,bool armed,
                bool requested,int sent,int input,int effective,int gear,float rpm,float speed,
                const char *state,int lever,bool applied,const char *model,
                int target,const PedalSample &pedals,const char *shift,int ignition,int sent_ignition,
                const CruiseInputs &cc){
        if(!file)return;
        // The input poll can precede this frame's telemetry. Keep exactly
        // one preceding sample so a cancellation on the first press is visible.
        const bool recent=previous_time && now>=previous_time && now-previous_time<250;
        const float before=recent?previous_target:-1.f;
        const bool neutral=recent && previous_gear>0 && gear==0;
        previous_time=now;previous_target=cc.target;previous_gear=gear;
        const char *event=nullptr;
        const bool attempt=shift && !strcmp(shift,"attempt");
        if((pressed && !held) || attempt){
            if(attempts.size()>=6)attempts.pop_front();
            attempts.emplace_back("\n");
            held=pressed;start=now;step=0;after=attempt?now:0;event=attempt?shift:"down";
        }else if(!pressed && held){
            held=false;after=now;step=0;event="up";
        }else if(pressed){
            constexpr unsigned points[]={150,500,1000,2000};
            while(step<4 && now-start>=points[step]){++step;event="hold";}
            if(pedals.running!=last_engine || pedals.electric!=last_power)event="engine";
            if(ignition && ignition!=sent_ignition)event=ignition==2?"power-on":"starter";
            else if(sent_ignition)event="sent";
        }else if(after && now>=after){
            constexpr unsigned points[]={100,180,300,400,500,600,800,1200,1600,2000,2500,3100,3600};
            constexpr auto count=sizeof(points)/sizeof(*points);
            const auto previous=step;
            while(step<count && now-after>=points[step])++step;
            if(step!=previous)event=previous<3 && step>=3?"released":"follow";
            if(shift)event=shift;
            if(step==count)after=0;
        }
        if(!event && (held || after)){
            if(before>0 && cc.target==0)event="cc-off";
            else if(before==0 && cc.target>0)event="cc-on";
            else if(neutral && cc.target>0)event="neutral";
        }
        last_engine=pedals.running;last_power=pedals.electric;
        if(!event || attempts.back().size()>=8192)return;
        char line[384];
        auto gear_text=gear==INT_MIN?std::string("?"):std::to_string(gear);
        snprintf(line,sizeof line,"%llu %s %s %d %d %d %d %d %d %s %.0f %.1f %s %d %d %s %d %d %d %d %d %d %d %d %d %d %.1f %.1f %d %d %d\n",
                 (unsigned long long)(now-start),event,mode,int(active),int(armed),
                 int(requested),sent>0?1:sent,input,effective,gear_text.c_str(),rpm,speed,state,lever,int(applied),model,
                 target,sent,pedals.throttle,pedals.effective,pedals.brake,pedals.running,pedals.parking,
                 pedals.electric,ignition,sent_ignition,
                 before>=0?before*3.6f:-1.f,cc.target>=0?cc.target*3.6f:-1.f,
                 cc.effective_brake>=0?int(cc.effective_brake*100+.5f):-1,cc.motor,cc.retarder);
        attempts.back()+=line;
        publish();
    }
};

// Preserve launches even after the short clutch summary rotates on road
// shifts. Only record a short window, with disk writes batched off-thread.
struct LaunchReport:SnapshotLog {
    bool active=false,held=false;
    unsigned number=0;
    ULONGLONG start=0,up=0,last=0,published=0;
    int previous_gear=0,previous_ignition=0,previous_sent=0,previous_running=-1,previous_power=-1;
    const char *version=nullptr,*previous_status=nullptr;

    bool open(const std::wstring &path,const char *build){
        if(!connect(path))return false;
        version=build;active=held=false;number=0;
        header="version\ttrial\tms\tafter_up_ms\tsim_us\tidle_drop_rpm\tidle_rpm\tphase\tgear\tlever\tkmh\trpm\taccel_z_mps2\t"
               "target_pct\tsent_pct\tinput_pct\teffective_pct\tgas_pct\teffective_gas_pct\tbrake_pct\t"
               "engine_on\telectric_on\tparking\th_applied\tstart_status\tignition_request\tignition_sdk\n";
        // Keep the previous file until this session has data.
        return true;
    }
    void cancel(){
        if(!active)return;
        active=held=false;
        if(file)publish();
    }
    void close(){cancel();SnapshotLog::close();}
    void sample(ULONGLONG now,bool pressed,float kmh,float rpm,int gear,int lever,
                int drop,int idle,const char *phase,int target,int sent,int input,int effective,
                const PedalSample &p,bool applied,const char *status,int ignition,int sdk){
        if(!file)return;
        const bool begin=pressed && !held;
        if(begin){
            cancel();
            if(!std::isfinite(kmh) || std::fabs(kmh)>=18)return;
            if(attempts.size()>=6)attempts.pop_front();
            attempts.emplace_back();++number;active=held=true;start=now;up=0;
        }
        if(!active)return;
        const bool release=held && !pressed;
        if(release){held=false;up=now;}
        const bool changed=begin || release || previous_gear!=gear || previous_running!=p.running ||
            previous_power!=p.electric || previous_ignition!=ignition || previous_sent!=sdk ||
            previous_status!=status;
        // Retain the slow roll on idle as well as the initial bite.
        const bool end=!pressed && now-up>=15000;
        auto &rows=attempts.back();
        // Capture the short interval between the button press, SDK input
        // and actual disengagement. Afterwards keep the sparse hold samples.
        const unsigned interval=pressed && now-start>200?200:!pressed && now-up>=2500?100:15;
        if(!changed && !end && (now-last<interval || (pressed && rows.size()>6500)))return;
        if(pressed && rows.size()>12000)return;
        if(rows.size()>=36000){cancel();return;}
        previous_gear=gear;previous_running=p.running;previous_power=p.electric;
        previous_ignition=ignition;previous_sent=sdk;previous_status=status;last=now;
        char line[384];
        auto actual=gear==INT_MIN?std::string("?"):std::to_string(gear);
        snprintf(line,sizeof line,
            "%s\t%u\t%llu\t%lld\t%llu\t%d\t%d\t%s\t%s\t%d\t%.3f\t%.0f\t%.3f\t"
            "%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%s\t%d\t%d\n",
            version,number,(unsigned long long)(now-start),pressed?-1LL:(long long)(now-up),
            (unsigned long long)p.sim_us,drop,idle,phase,actual.c_str(),lever,kmh,rpm,p.accel_z,
            target,sent,input,effective,p.throttle,p.effective,p.brake,p.running,p.electric,p.parking,
            int(applied),status,ignition,sdk);
        rows+=line;
        if(end)cancel();
        else if(changed || now-published>=250){published=now;publish();}
    }
};
}

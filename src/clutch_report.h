#pragma once
#include "ats/binding_worker.h"
#include <climits>
#include <cstdio>
#include <deque>
#include <memory>
#include <string>

namespace roadtrip {
struct PedalSample {
    int throttle=-1,effective=-1,brake=-1,running=-1,parking=-1,electric=-1;
};

// Limited to clutch and lever attempts. Never record keyboard events.
struct ClutchReport {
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
    ULONGLONG start=0,after=0;
    unsigned step=0;
    bool held=false;
    int last_engine=-1,last_power=-1;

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
        std::string data=header;
        for(auto &attempt:attempts)data+=attempt;
        AcquireSRWLockExclusive(&file->lock);
        data.swap(file->pending);
        ReleaseSRWLockExclusive(&file->lock);
        writer.request();
    }
    bool open(const std::wstring &path,const char *version){
        file=std::make_shared<File>();file->path=path;
        if(!writer.start(file,flush)){file.reset();return false;}
        attempts.clear();held=false;after=0;
        header=std::string("Road Trip Shift ")+version+
            " | clutch check | -1 = no signal, ? = unavailable\n"
            "ms event mode device armed request sdk input_pct effective_pct gear rpm kmh h_state lever applied model "
            "target_pct sent_pct throttle_pct effective_throttle_pct brake_pct engine_on parking electric_on ignition_request ignition_sdk\n";
        publish();
        return true;
    }
    void close(){
        if(!file)return;
        if(writer.stop(2000))flush(file);
        file.reset();
    }
    void cancel(){
        if(!file || (!held && !after))return;
        attempts.back()+="reset\n";
        held=false;after=0;publish();
    }
    void sample(ULONGLONG now,bool pressed,const char *mode,bool active,bool armed,
                bool requested,int sent,int input,int effective,int gear,float rpm,float speed,
                const char *state,int lever,bool applied,const char *model,
                int target,const PedalSample &pedals,const char *shift,int ignition,int sent_ignition){
        if(!file)return;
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
            if(ignition)event=ignition==2?"power-on":"starter";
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
        last_engine=pedals.running;last_power=pedals.electric;
        if(!event || attempts.back().size()>=8192)return;
        char line[320];
        auto gear_text=gear==INT_MIN?std::string("?"):std::to_string(gear);
        snprintf(line,sizeof line,"%llu %s %s %d %d %d %d %d %d %s %.0f %.1f %s %d %d %s %d %d %d %d %d %d %d %d %d %d\n",
                 (unsigned long long)(now-start),event,mode,int(active),int(armed),
                 int(requested),sent>0?1:sent,input,effective,gear_text.c_str(),rpm,speed,state,lever,int(applied),model,
                 target,sent,pedals.throttle,pedals.effective,pedals.brake,pedals.running,pedals.parking,
                 pedals.electric,ignition,sent_ignition);
        attempts.back()+=line;
        publish();
    }
};
}

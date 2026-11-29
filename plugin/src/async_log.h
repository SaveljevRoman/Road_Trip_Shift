#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include "rolling_log.h"

namespace roadtrip {
// SDK callbacks enqueue formatted records. The writer owns all file handles.
class AsyncLog {
public:
    struct Destination {
        std::wstring directory,session,status;
        std::string header;
        size_t quota=0;
    };
    static constexpr size_t queue_limit=1024;

    AsyncLog()=default;
    AsyncLog(const AsyncLog&)=delete;
    AsyncLog& operator=(const AsyncLog&)=delete;
    ~AsyncLog(){if(thread)CloseHandle(thread);}

    bool start(Destination destination) {
        if(state)return false;
        // Allow an earlier session to finish after a bounded shutdown wait.
        // Two writers must never rotate or publish status in the same folder.
        if(thread && !join(0))return false;
        auto next=new State;
        next->destination=std::move(destination);
        next->queue.reserve(queue_limit);
        next->wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!next->wake ||
           !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,(LPCWSTR)&run,&next->module)) {
            release(next);release(next);return false;
        }
        thread=CreateThread(nullptr,0,run,next,0,nullptr);
        if(!thread) {
            FreeLibrary(next->module);
            release(next);release(next);return false;
        }
        state=next;return true;
    }
    void event(const char *text) {enqueue(true,text);}
    void sample(const char *text,const char *status=nullptr) {enqueue(false,text,status);}
    bool stop(DWORD timeout_ms) {
        if(state) {
            AcquireSRWLockExclusive(&state->lock);
            state->stopping=true;
            ReleaseSRWLockExclusive(&state->lock);
            SetEvent(state->wake);
            release(state);state=nullptr;
        }
        return join(timeout_ms);
    }
private:
    struct Record {bool event;std::string text;};
    struct State {
        volatile LONG refs=2;
        SRWLOCK lock=SRWLOCK_INIT;
        HANDLE wake=nullptr;
        HMODULE module=nullptr;
        Destination destination;
        std::vector<Record> queue;
        std::string status;
        uint64_t dropped=0;
        bool stopping=false;
    };
    State *state=nullptr;
    HANDLE thread=nullptr;

    void enqueue(bool event,const char *text,const char *status=nullptr) {
        if(!state)return;
        Record record{event,text};
        std::string snapshot=status?status:"";
        AcquireSRWLockExclusive(&state->lock);
        if(state->queue.size()<queue_limit)state->queue.push_back(std::move(record));
        else ++state->dropped;
        // Keep the most recent status even when the log queue fills.
        if(status)state->status.swap(snapshot);
        ReleaseSRWLockExclusive(&state->lock);
        SetEvent(state->wake);
    }
    bool join(DWORD timeout_ms) {
        if(!thread)return true;
        if(WaitForSingleObject(thread,timeout_ms)!=WAIT_OBJECT_0)return false;
        CloseHandle(thread);thread=nullptr;return true;
    }
    static void release(State *s) {
        if(InterlockedDecrement(&s->refs))return;
        if(s->wake)CloseHandle(s->wake);
        delete s;
    }
    static void write_status(const std::wstring &path,const std::string &snapshot) {
        const auto temporary=path+L".tmp";
        FILE *file=_wfopen(temporary.c_str(),L"wb");
        if(!file)return;
        const bool written=std::fwrite(snapshot.data(),1,snapshot.size(),file)==snapshot.size();
        const bool closed=std::fclose(file)==0;
        if(!written || !closed || !MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING))
            DeleteFileW(temporary.c_str());
    }
    static void drain(State *s) {
        RollingLog log;
        const auto &destination=s->destination;
        log.begin(destination.directory,destination.session,destination.header.c_str(),destination.quota);
        std::vector<Record> batch;
        batch.reserve(queue_limit);
        for(;;) {
            WaitForSingleObject(s->wake,INFINITE);
            std::string status;
            AcquireSRWLockExclusive(&s->lock);
            batch.swap(s->queue);
            status.swap(s->status);
            uint64_t dropped=std::exchange(s->dropped,0);
            const bool stopping=s->stopping;
            ReleaseSRWLockExclusive(&s->lock);
            for(const auto &record:batch) {
                if(record.event)log.event(record.text.c_str());
                else log.sample(record.text.c_str());
            }
            batch.clear();
            if(dropped) {
                char line[128];
                std::snprintf(line,sizeof line,"%llu LOG_QUEUE_DROPPED count=%llu\n",
                    (unsigned long long)GetTickCount64(),(unsigned long long)dropped);
                log.event(line);
            }
            if(!status.empty())write_status(destination.status,status);
            log.flush();
            if(stopping)break;
        }
    }
    static DWORD WINAPI run(void *context) {
        auto s=static_cast<State*>(context);
        drain(s);
        const HMODULE module=s->module;
        release(s);
        FreeLibraryAndExitThread(module,0);
        return 0;
    }
};
}

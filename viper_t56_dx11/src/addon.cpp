#include "dx11.hpp"
#include <reshade.hpp>
#include <atomic>
#include <bit>
#include <chrono>

namespace {
namespace api=reshade::api;
using Event=reshade::addon_event;

void note(const char* line) {
    reshade::log::message(reshade::log::level::info,line);
}
std::atomic<api::device*> active{};
SRWLOCK lock=SRWLOCK_INIT;
t56::Renderer renderer(note);
bool failed=false;
std::atomic<bool> linked{},bridgeLinked{},vibrating{};
int preview=t56::off;
uint64_t previewAt{};
unsigned samples{};
thread_local bool inside=false;

struct Guard {
    Guard() { AcquireSRWLockExclusive(&lock); }
    ~Guard() { ReleaseSRWLockExclusive(&lock); }
};

uint64_t milliseconds() {
    using namespace std::chrono;
    return uint64_t(duration_cast<std::chrono::milliseconds>(steady_clock::now().time_since_epoch()).count());
}

t56::Drive driveFromReader() {
    // The telemetry reader is loaded by the SCS SDK. Borrow a counted reference for this call only.
    HMODULE reader=nullptr;
    t56::Drive value{};
    if (!GetModuleHandleExW(0,L"viper_t56_reader.dll",&reader)) return value;
    const auto get=std::bit_cast<void(*)(t56::Drive*)>(GetProcAddress(reader,"T56ReadDriveV2"));
    if(get) get(&value);
    else if(auto old=std::bit_cast<int(*)()>(GetProcAddress(reader,"T56ReadGearV1"))) value.gear=old();
    FreeLibrary(reader);
    if (get && !linked.exchange(true)) note("[T56] SCS reader connected");
    if(!t56::usable(value.gear)) return {};
    if(value.rpm && !vibrating.exchange(true)) note("[T56] Engine RPM received. Vibration enabled.");
    HMODULE rts=nullptr;
    if(value.h && GetModuleHandleExW(0,L"road_trip_shift.dll",&rts)) {
        const auto read=std::bit_cast<int(*)()>(GetProcAddress(rts,"RoadTripShiftT56IntentV1"));
        const int request=read ? read():t56::off;
        if(t56::usable(request)) value.intent=int8_t(request);
        FreeLibrary(rts);
        if(read && !bridgeLinked.exchange(true)) note("[T56] Road Trip Shift H lever connected");
    }
    return value;
}

void trace(t56::Drive drive,uint64_t now) {
    if(samples>=8) return;
    if(!drive.h || !t56::usable(drive.gear)) {preview=t56::off;return;}
    if(drive.intent==preview && preview!=drive.gear) return;
    if(t56::usable(preview)) {
        char line[120];
        std::snprintf(line,sizeof line,"[T56] H request=%d %s after %llu ms, actual=%d",preview,
            preview==drive.gear?"confirmed":"withdrawn",(unsigned long long)(now-previewAt),drive.gear);
        note(line);++samples;
    }
    preview=drive.gear!=drive.intent?drive.intent:t56::off;
    previewAt=now;
}

void present(api::command_queue* queue,api::swapchain*,const api::rect*,const api::rect*,uint32_t,const api::rect*) {
    if (!queue) return;
    auto* dev=queue->get_device();
    if (!dev || dev->get_api()!=api::device_api::d3d11) return;
    const auto drive=driveFromReader();
    Guard guard;
    if (failed) return;
    if (active && active!=dev) renderer.clear();
    const auto now=milliseconds();
    trace(drive,now);
    renderer.begin(drive,now);
    active=t56::usable(drive.gear)?dev:nullptr;
}

bool draw(api::command_list* list,uint32_t count,uint32_t instances,uint32_t first,int32_t base,uint32_t firstInstance) {
    auto* dev=active.load(std::memory_order_relaxed);
    if (!dev || instances!=1 || firstInstance || !list) return false;
    const int which=t56::candidate(count);
    if (which<0 || inside || list->get_device()!=dev) return false;
    auto* ctx=reinterpret_cast<ID3D11DeviceContext*>(list->get_native());
    if (!ctx || ctx->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE) return false;
    if (!TryAcquireSRWLockExclusive(&lock)) return false;
    inside=true;
    bool handled=false;
    try {
        if (active==dev && !failed) handled=renderer.draw(ctx,which,first,base);
    } catch (...) {
        active=nullptr;
        failed=true;
        renderer.clear();
        note("[T56] Graphics disabled after an internal error");
    }
    inside=false;
    ReleaseSRWLockExclusive(&lock);
    return handled;
}

void reset(api::swapchain* chain,bool) {
    Guard guard;
    if (active && chain && chain->get_device()==active) {
        active=nullptr;
        renderer.clear();
    }
}

void closeDevice(api::device* dev) {
    Guard guard;
    if (active==dev) { active=nullptr;renderer.clear(); }
}
}

extern "C" {
__declspec(dllexport) const char* NAME="Viper T56 DX11";
__declspec(dllexport) const char* DESCRIPTION="Visual shift lever for the 2002 Viper GTS. Read-only SCS telemetry.";

__declspec(dllexport) bool AddonInit(HMODULE self,HMODULE host) {
    if(!reshade::register_addon(self,host)) return false;
    reshade::register_event<Event::present>(present);
    reshade::register_event<Event::draw_indexed>(draw);
    reshade::register_event<Event::destroy_swapchain>(reset);
    reshade::register_event<Event::destroy_device>(closeDevice);
    note("[T56] DX11 visual v0.2.0 ready (H preview, RPM, revised boot)");
    return true;
}
__declspec(dllexport) void AddonUninit(HMODULE self,HMODULE host) {
    active=nullptr;
    reshade::unregister_event<Event::draw_indexed>(draw);
    reshade::unregister_event<Event::present>(present);
    reshade::unregister_event<Event::destroy_swapchain>(reset);
    reshade::unregister_event<Event::destroy_device>(closeDevice);
    { Guard guard;renderer.clear(); }
    reshade::unregister_addon(self,host);
}
}

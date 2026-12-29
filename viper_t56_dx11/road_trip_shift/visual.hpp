#pragma once
#include <atomic>
#include <cstdint>
#include <windows.h>

// One-way snapshot for the graphics add-on. No rendering calls, files, keys,
// control writes or dependencies on the lifetime of the consumer.
namespace rts_visual {
inline std::atomic<uint64_t> intent{0};
inline void clear() { intent.store(0); }
inline void publish(uint64_t now,bool engaged,int actual,int selected) {
    if (!engaged || actual==selected || actual< -1 || actual>6 || selected< -1 || selected>6) {
        clear();
        return;
    }
    // Keep the first timestamp even if a failed request persists for many frames.
    const unsigned code=unsigned(selected+2);
    if ((intent.load()&255)!=code) intent.store((now<<8)|code);
}
inline int read(uint64_t now) {
    const auto value=intent.load();
    return value && now-(value>>8)<=180 ? int(value&255)-2 : -99;
}
}

extern "C" __declspec(dllexport) int RoadTripShiftT56IntentV1() {
    return rts_visual::read(GetTickCount64());
}

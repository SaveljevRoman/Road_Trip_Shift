#pragma once
#include <atomic>
#include <cstdint>
#include <windows.h>

// One-way channel. Only the SDK thread touches game state. ReShade reads
// a compact snapshot and the optional, short-lived H shift request.
namespace rts_visual {
constexpr int off=-99;
constexpr bool usable(int gear) { return gear>=-1 && gear<=6; }
struct Drive {
    int gear{off};
    uint16_t rpm{};
    bool h{};
    int8_t intent{off};
};
static_assert(sizeof(Drive)==8 && std::atomic<Drive>::is_always_lock_free);
inline std::atomic<Drive> published{Drive{}};
inline std::atomic<uint64_t> intent{0};
inline void clear() { intent.store(0); }
inline void reset() { published.store({});clear(); }
inline void frame(bool active,int gear,float rpm,bool running,bool h) {
    Drive value{};
    if(active && usable(gear)) {
        value.gear=gear;
        value.h=h;
        if(running && rpm>=300 && rpm<=10000)value.rpm=uint16_t(rpm+.5f);
    }
    published.store(value);
}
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
    return value && now-(value>>8)<=180 ? int(value&255)-2 : off;
}
inline Drive snapshot() {
    auto value=published.load();
    if(value.h)value.intent=int8_t(read(GetTickCount64()));
    return value;
}
bool start(HMODULE self);
void stop(HMODULE self);
}

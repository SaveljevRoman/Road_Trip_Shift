// Test-only publisher for an offscreen ReShade host. The game never loads it.
#include "../road_trip_shift/visual.hpp"
extern "C" __declspec(dllexport) void TestSelect(int actual,int goal) {
    rts_visual::publish(GetTickCount64(),true,actual,goal);
}

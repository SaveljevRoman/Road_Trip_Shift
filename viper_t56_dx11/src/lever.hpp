#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace t56 {
constexpr int off = -99;
constexpr bool usable(int gear) { return gear >= -1 && gear <= 6; }
struct Drive {
    int gear{off};
    uint16_t rpm{};
    bool h{};
    int8_t intent{off};
};
static_assert(sizeof(Drive)==8);
struct Pose {
    float x{}, z{};
    bool operator==(const Pose&) const = default;
};
constexpr Pose gates[] = {{2,-1},{0,0},{-1,-1},{-1,1},{0,-1},{0,1},{1,-1},{1,1}};
constexpr Pose gate(int gear) { return usable(gear) ? gates[gear + 1] : Pose{}; }
constexpr float ease(float t) { return t*t*(3-2*t); }
inline float ramp(float a, float b, float v) { return ease(std::clamp((v-a)/(b-a),0.f,1.f)); }

// The gate is continuous even if a new command arrives partway through a shift.
struct Motion {
    int target=off;
    Pose start{};
    uint64_t began{};
    static constexpr uint64_t travel_ms=120;
    uint64_t duration=travel_ms;

    Pose at(uint64_t ms) const {
        const auto end=gate(target);
        if (ms>=began+duration || start==end) return end;
        if (ms<=began) return start;
        const float u=float(ms-began)/float(duration);
        if (start.x==end.x) return {start.x,std::lerp(start.z,end.z,ease(u))};
        const float a=std::abs(start.z), b=std::sqrt(std::abs(end.x-start.x));
        const float c=std::abs(end.z), s=u*(a+b+c);
        if (s<a) return {start.x,start.z*(1-ease(s/a))};
        if (s<a+b || c==0) return {std::lerp(start.x,end.x,ease(std::clamp((s-a)/b,0.f,1.f))),0};
        return {end.x,end.z*ease(std::clamp((s-a-b)/c,0.f,1.f))};
    }
    Pose update(int gear, uint64_t ms) {
        if (!usable(gear)) { *this={}; return {}; }
        if (gear!=target) {
            start=usable(target) ? at(ms) : gate(gear);
            target=gear;
            began=ms;
        }
        return at(ms);
    }
};

// Keep mechanical travel separate from the small elastic response of the
// knob. A rejected selection must never leave the animation in a false gear.
struct Dynamics {
    Motion path;
    bool waiting{},strike{};
    int confirmed=off;
    uint64_t previous{};
    float phase{},strength{},speed{};
    static constexpr uint64_t settle_ms=76;
    static constexpr float tau=6.28318530718f;

    Pose update(Drive input,uint64_t now) {
        if(!usable(input.gear)) { *this={}; return {}; }
        const bool first=!usable(confirmed);
        const auto dt=first || now<previous ? 0u : unsigned(std::min<uint64_t>(now-previous,80));
        previous=now;
        if(first) path.update(input.gear,now);
        if(waiting) {
            // Hold midway through the gate while ATS decides. Preserve the
            // remaining travel on confirmation instead of starting it again.
            const uint64_t limit=path.duration*55/100;
            if(now>path.began+limit) path.began=now-limit;
        }
        const bool lead=input.h && usable(input.intent) && input.intent!=input.gear;
        const int desired=lead?int(input.intent):input.gear;
        if(desired!=path.target) {
            path.start=path.at(now);
            path.target=desired;
            path.duration=lead ? (path.start.x==gate(desired).x?80:96) :
                          waiting ? 80 : Motion::travel_ms;
            // Account for part of the rendering frame that received the command.
            path.began=lead && now>=8 ? now-8 : now;
            strike=!lead && input.gear!=confirmed && input.gear!=0;
        } else if(waiting && !lead) {
            strike=input.gear!=0;
        }
        waiting=lead;
        confirmed=input.gear;
        Pose result=path.at(now);
        const auto end=path.began+path.duration;
        if(strike && now>=end && now-end<settle_ms) {
            const float t=float(now-end)/float(settle_ms);
            result.z+=gate(confirmed).z*.044f*std::sin(tau*t)*(1-t)*(1-t);
        }
        if(input.rpm==0) {
            strength=speed=phase=0;
        } else {
            // Filter RPM and attenuate high frequencies at low frame rates.
            // At warm idle the centre of the knob travels about 0.5 mm sideways.
            const float step=float(dt);
            speed=speed==0?float(input.rpm):std::lerp(speed,float(input.rpm),1-std::exp(-step/85));
            const float hz=std::clamp(5.f+.003f*speed,6.f,13.f);
            const float gain=(1.f-.45f*ramp(1350,4750,speed))*(1-ramp(.31f,.55f,hz*step*.001f));
            strength=std::lerp(strength,gain,1-std::exp(-step/65));
            phase=std::fmod(phase+hz*step*.001f,2.f);
            const float level=strength*(waiting || now<end ? .32f:1.f);
            result.x+=.023f*level*std::sin(tau*phase);
            result.z+=.011f*level*std::sin(tau*(1.5f*phase+.16f));
        }
        return result;
    }
};

struct Vec { float x,y,z; };
static_assert(sizeof(Vec)==12);
inline Vec read3(const uint8_t* src) { Vec v; std::memcpy(&v,src,sizeof v); return v; }
inline void put3(uint8_t* dst,Vec v) { std::memcpy(dst,&v,sizeof v); }
inline bool samePoint(Vec p, Vec q, float tol=.00035f) {
    return std::abs(p.x-q.x)<tol && std::abs(p.y-q.y)<tol && std::abs(p.z-q.z)<tol;
}
constexpr Vec pivot{.32531f,-.530f,-.56755f}; // metres, cabin coordinates
struct Tilt {
    float x,y,z;
    explicit Tilt(Pose p) : x(.177f*p.x),z(.245f*p.z) {
        y=std::sqrt(1-x*x-z*z);
    }
    Vec rotate(Vec p) const {
        const auto d=p.y-(x*p.x+z*p.z)/(1+y);
        return {p.x+x*d, y*p.y-x*p.x-z*p.z, p.z+z*d};
    }
    Vec move(Vec p,float weight) const {
        Vec dst=rotate({p.x-pivot.x,p.y-pivot.y,p.z-pivot.z});
        return {std::lerp(p.x,dst.x+pivot.x,weight),std::lerp(p.y,dst.y+pivot.y,weight),
                std::lerp(p.z,dst.z+pivot.z,weight)};
    }
};

struct Part { unsigned piece,vertices,indices,selected; Vec lo,hi; };
// Per-piece counts and extents measured on ATS 1.62.3.2s. Never identify by index count alone.
constexpr Part parts[] = {
    {5,711,2730,52,{-.306512f,-.483897f,-.707397f},{1.073513f,-.070289f,.640092f}},
    {11,1587,4770,116,{-.378864f,-.743172f,-1.095810f},{.498576f,.154155f,.880842f}},
    {18,137,540,137,{.299911f,-.420811f,-.574158f},{.350711f,-.375677f,-.560940f}},
    {19,464,2184,464,{.251217f,-.498644f,-.635548f},{.373663f,-.452855f,-.496327f}},
    {34,363,1512,363,{.300411f,-.420311f,-.592449f},{.350211f,-.376160f,-.542649f}}
};
constexpr unsigned all_parts=(1u<<std::size(parts))-1;
inline int candidate(unsigned n) {
    for (unsigned i=0;i<std::size(parts);++i) if(parts[i].indices==n) return int(i);
    return -1;
}
inline bool included(unsigned piece,Vec p) {
    float x=std::abs(p.x-pivot.x), z=std::abs(p.z-pivot.z);
    if (piece==5) return x<.007f && z<.007f && p.y>-.458f && p.y<-.417f;
    if (piece==11) return x<.0155f && z<.0155f && p.y>-.377f && p.y<-.370f;
    return piece==18 || piece==19 || piece==34;
}
inline float boot(Vec p) {
    const float r=std::hypot(p.x-pivot.x,p.z-pivot.z);
    // Distribute the bend along the full leather skirt. Easing both axes
    // concentrated too much strain in one ring when moving into reverse.
    const float height=std::clamp((p.y+.483f)/.0245f,0.f,1.f);
    return height*(1-ramp(.024f,.043f,r));
}

struct Rig {
    struct Mask { unsigned offset; float weight; };
    std::vector<Mask> mask;
    unsigned stride{}, xyz{};
    bool basis{};

    // Require a compact range, full extents, correct moving counts and no split triangles.
    bool identify(const Part& spec, std::span<const uint8_t> v, unsigned step,
                  std::span<const uint32_t> indices) {
        mask.clear();
        if (step<12 || step>128 || step%4 || v.size()!=size_t(step)*spec.vertices ||
            indices.size()!=spec.indices) return false;
        for (auto k:indices) if (k>=spec.vertices) return false;
        std::vector<uint8_t> selected(spec.vertices);
        for (unsigned pos=0;pos+12<=step;pos+=4) {
            Vec lo{10,10,10},hi{-10,-10,-10};
            unsigned n=0;
            bool valid=true, canRotate=(pos==0 && step==52);
            for (unsigned i=0;i<spec.vertices;i++) {
                const auto* src=v.data()+step*i+pos;
                const Vec p=read3(src);
                if (!(p.x>=spec.lo.x-.00035f && p.x<=spec.hi.x+.00035f &&
                      p.y>=spec.lo.y-.00035f && p.y<=spec.hi.y+.00035f &&
                      p.z>=spec.lo.z-.00035f && p.z<=spec.hi.z+.00035f)) { valid=false;break; }
                lo={std::min(lo.x,p.x),std::min(lo.y,p.y),std::min(lo.z,p.z)};
                hi={std::max(hi.x,p.x),std::max(hi.y,p.y),std::max(hi.z,p.z)};
                selected[i]=included(spec.piece,p);
                n+=selected[i];
                if (canRotate) {
                    const auto a=read3(src+12),b=read3(src+24);
                    canRotate=std::abs(a.x*a.x+a.y*a.y+a.z*a.z-1)<.01f &&
                              std::abs(b.x*b.x+b.y*b.y+b.z*b.z-1)<.01f &&
                              std::abs(a.x*b.x+a.y*b.y+a.z*b.z)<.03f;
                }
            }
            if (!valid || !samePoint(lo,spec.lo) || !samePoint(hi,spec.hi) || n!=spec.selected) continue;
            for (size_t j=0;j<indices.size();j+=3)
                if (selected[indices[j]]!=selected[indices[j+1]] ||
                    selected[indices[j]]!=selected[indices[j+2]]) return false;
            for(unsigned i=0;i<spec.vertices;i++) if (selected[i]) {
                const unsigned at=i*step+pos;
                const float w=spec.piece==19 ? boot(read3(v.data()+at)) : 1.f;
                if (w>0) mask.push_back({at,w});
            }
            stride=step; xyz=pos; basis=canRotate;
            return !mask.empty();
        }
        return false;
    }

    void bend(std::span<const uint8_t> source, uint8_t* dest, Pose pose) const {
        std::memcpy(dest,source.data(),source.size());
        if (pose==Pose{}) return;
        const Tilt tilt(pose);
        for(const auto& [at,weight] : mask) {
            put3(dest+at,tilt.move(read3(source.data()+at),weight));
            if (basis) for (auto j:{12u,24u}) {
                auto p=read3(source.data()+at+j),q=tilt.rotate(p);
                Vec v{std::lerp(p.x,q.x,weight),std::lerp(p.y,q.y,weight),std::lerp(p.z,q.z,weight)};
                const float inv=1/std::sqrt(v.x*v.x+v.y*v.y+v.z*v.z);
                put3(dest+at+j,{v.x*inv,v.y*inv,v.z*inv});
            }
        }
    }
};
}

#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdio>
#include <vector>
#include "lever.hpp"

namespace t56 {
using Microsoft::WRL::ComPtr;
using Buffer=ComPtr<ID3D11Buffer>;
using Context=ID3D11DeviceContext;
using Log=void(*)(const char*);

class Renderer {
    enum class Phase { empty, indices, positions, verified, reject };
    struct Draw {
        Buffer vb,ib;
        UINT offset{},stride{},bytes{},ibOffset{},firstIndex{};
        INT base{};
        bool same(const Draw& b) const {
            return vb.Get()==b.vb.Get() && ib.Get()==b.ib.Get() && offset==b.offset &&
                stride==b.stride && bytes==b.bytes && ibOffset==b.ibOffset &&
                firstIndex==b.firstIndex && base==b.base;
        }
    };
    struct Record {
        Draw draw;
        int which=-1;
        uint64_t frame{};
        Phase phase=Phase::empty;
        Buffer staging, animated;
        UINT startByte{};
        std::vector<uint32_t> indices;
        std::vector<uint8_t> original, shifted;
        Rig rig;
        Pose lastPose{};
    };
    // Small bounded cache. References protect against re-use of a released COM pointer.
    std::array<Record,48> records;
    Log log;
    Dynamics motion;
    Pose pose{};
    unsigned seen{},reported{},touched{},issued{},budget{},candidates{},attempts{};
    unsigned unsupported{},badRange{},badPosition{};
    bool armed{}, running{};
    uint64_t serial{};
    void report(const char* note, const Record& rec);
    bool capture(Context*,Record&,ID3D11Buffer*,uint64_t,UINT);
    void advance(Context*,Record&);
    bool replace(Context*,Record&);
public:
    explicit Renderer(Log sink):log(sink){}
    void begin(Drive input, uint64_t now);
    void begin(int gear, uint64_t now) { begin(Drive{gear},now); }
    void clear();
    bool draw(Context*,int which,UINT firstIndex,INT base);
    bool ready() const { return armed; }
    unsigned drawn() const { return issued; }
    friend struct OfflineChecks;
};
}

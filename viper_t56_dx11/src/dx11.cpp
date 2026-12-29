#include "dx11.hpp"

namespace t56 {
namespace {
struct Mapping {
    Context* ctx;
    ID3D11Buffer* buffer;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT status;
    Mapping(Context* c,ID3D11Buffer* b,D3D11_MAP how,UINT flags)
        :ctx(c),buffer(b),status(c->Map(b,0,how,flags,&mapped)){}
    ~Mapping() { if (SUCCEEDED(status)) ctx->Unmap(buffer,0); }
    uint8_t* data() const {return static_cast<uint8_t*>(mapped.pData);}
};
bool create(Context* ctx,Buffer& out,UINT size,bool read) {
    ComPtr<ID3D11Device> device;
    ctx->GetDevice(device.GetAddressOf());
    D3D11_BUFFER_DESC d{};
    d.ByteWidth=size;
    d.Usage=read?D3D11_USAGE_STAGING:D3D11_USAGE_DEFAULT;
    d.BindFlags=read?0:D3D11_BIND_VERTEX_BUFFER;
    d.CPUAccessFlags=read?D3D11_CPU_ACCESS_READ:0;
    return SUCCEEDED(device->CreateBuffer(&d,nullptr,out.ReleaseAndGetAddressOf()));
}
}

void Renderer::report(const char* note,const Record& r) {
    char text[200];
    std::snprintf(text,sizeof text,"[T56] %s piece=%u indices=%u stride=%u xyz=%u movable=%zu basis=%u base=%d startByte=%u",
        note,parts[r.which].piece,parts[r.which].indices,r.draw.stride,r.rig.xyz,r.rig.mask.size(),
        unsigned(r.rig.basis),r.draw.base,r.startByte);
    log(text);
}

void Renderer::clear() {
    for(auto& rec:records) rec=Record{};
    motion={};
    running=armed=false;
    serial=seen=issued=budget=0;
}

void Renderer::begin(Drive input, uint64_t now) {
    if (!usable(input.gear)) { if(running) clear(); return; }
    running=true;
    ++serial;
    const bool complete=seen==all_parts;
    if (complete && !armed && !reported) {
        log("[T56] Verified all five components in one frame. Visual shifts enabled.");
        reported=1;
    }
    if (serial==300 && !reported) {
        char msg[225];
        std::snprintf(msg,sizeof msg,"[T56] Waiting for interior. candidates=%02x verified=%02x last=%02x buffer=%02x index=%02x xyz=%02x expected=1f",
            candidates,touched,seen,unsupported,badRange,badPosition);
        log(msg);
    }
    armed=complete;
    seen=issued=0;
    budget=3;
    if (serial%120==0) for(auto& r:records) if (r.which>=0 && r.frame+120<serial) r=Record{};
    pose=motion.update(input,now);
}

bool Renderer::capture(Context* ctx,Record& r,ID3D11Buffer* src,uint64_t offset,UINT size) {
    D3D11_BUFFER_DESC d{};
    src->GetDesc(&d);
    if ((d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE) ||
        offset+size>d.ByteWidth || !create(ctx,r.staging,size,true)) {
        unsupported|=1u<<r.which;
        return false;
    }
    const D3D11_BOX box{UINT(offset),0,0,UINT(offset+size),1,1};
    ctx->CopySubresourceRegion(r.staging.Get(),0,0,0,0,src,0,&box);
    return true;
}

void Renderer::advance(Context* ctx,Record& r) {
    auto& d=r.draw;
    const auto& spec=parts[r.which];
    if (r.phase==Phase::empty) {
        const auto start=d.ibOffset+uint64_t(d.firstIndex)*d.bytes;
        r.phase=capture(ctx,r,d.ib.Get(),start,spec.indices*d.bytes)?Phase::indices:Phase::reject;
        return;
    }
    if (r.phase==Phase::indices) {
        r.indices.resize(spec.indices);
        {
            Mapping view(ctx,r.staging.Get(),D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT);
            if (view.status==DXGI_ERROR_WAS_STILL_DRAWING) return;
            if (FAILED(view.status)) { r.phase=Phase::reject; return; }
            for (unsigned i=0;i<spec.indices;i++) {
                uint32_t v=0;
                std::memcpy(&v,view.data()+i*d.bytes,d.bytes);
                r.indices[i]=v;
            }
        }
        const auto bounds=std::minmax_element(r.indices.begin(),r.indices.end());
        const auto minimum=*bounds.first;
        const int64_t first=int64_t(d.base)+minimum;
        if (*bounds.second-minimum!=spec.vertices-1 || minimum>INT32_MAX || first<0 || first>INT32_MAX) {
            badRange|=1u<<r.which; r.phase=Phase::reject; return;
        }
        std::vector<bool> used(spec.vertices);
        for(auto& j:r.indices){j-=minimum;used[j]=true;}
        if (std::find(used.begin(),used.end(),false)!=used.end()) {badRange|=1u<<r.which;r.phase=Phase::reject;return;}
        const uint64_t start=uint64_t(first)*d.stride;
        if (start+spec.vertices*d.stride>64ull*1024*1024) {
            unsupported|=1u<<r.which; r.phase=Phase::reject;return;
        }
        r.startByte=UINT(start);
        const uint64_t pos=uint64_t(d.offset)+start;
        r.phase=capture(ctx,r,d.vb.Get(),pos,spec.vertices*d.stride)?Phase::positions:Phase::reject;
        return;
    }
    if (r.phase==Phase::positions) {
        r.original.resize(spec.vertices*d.stride);
        {
            Mapping view(ctx,r.staging.Get(),D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT);
            if (view.status==DXGI_ERROR_WAS_STILL_DRAWING) return;
            if (FAILED(view.status)) {r.phase=Phase::reject;return;}
            std::memcpy(r.original.data(),view.data(),r.original.size());
        }
        r.staging.Reset();
        if (!r.rig.identify(spec,r.original,d.stride,r.indices)) {
            badPosition|=1u<<r.which;
            r.phase=Phase::reject;return;
        }
        // Keep the original index space. Other simultaneous streams still use
        // the game's BaseVertexLocation, strides, offsets and input layout.
        if (!create(ctx,r.animated,r.startByte+UINT(r.original.size()),false)) {
            unsupported|=1u<<r.which; r.phase=Phase::reject;return;
        }
        r.shifted.resize(r.original.size());
        r.indices.clear();
        r.phase=Phase::verified;
        if (!(touched&(1u<<r.which))) {
            report("verified",r);
            touched|=1u<<r.which;
        }
    }
}

bool Renderer::replace(Context* ctx,Record& r) {
    if (r.lastPose!=pose) {
        // Upload only the verified span. The unused prefix is never fetched.
        r.rig.bend(r.original,r.shifted.data(),pose);
        const D3D11_BOX region{r.startByte,0,0,r.startByte+UINT(r.shifted.size()),1,1};
        ctx->UpdateSubresource(r.animated.Get(),0,&region,r.shifted.data(),0,0);
        r.lastPose=pose;
    }
    // Replace and restore only the position stream. Do not touch the other slots.
    const auto& d=r.draw;
    ID3D11Buffer* vb=r.animated.Get();
    const UINT zero=0;
    ctx->IASetVertexBuffers(0,1,&vb,&d.stride,&zero);
    ctx->DrawIndexed(parts[r.which].indices,d.firstIndex,d.base);
    vb=d.vb.Get();
    ctx->IASetVertexBuffers(0,1,&vb,&d.stride,&d.offset);
    issued|=1u<<r.which;
    if (issued==all_parts && reported==1) {
        reported=2;
        log("[T56] First animated frame submitted. All five parts replaced.");
    }
    return true;
}

bool Renderer::draw(Context* ctx,int which,UINT firstIndex,INT base) {
    if (!running || which<0 || size_t(which)>=std::size(parts)) return false;
    D3D11_PRIMITIVE_TOPOLOGY topology{};
    ctx->IAGetPrimitiveTopology(&topology);
    if (topology!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST) return false;
    candidates|=1u<<which;
    Draw d;
    d.firstIndex=firstIndex; d.base=base;
    DXGI_FORMAT fmt{};
    ctx->IAGetIndexBuffer(d.ib.GetAddressOf(),&fmt,&d.ibOffset);
    d.bytes=fmt==DXGI_FORMAT_R16_UINT?2:fmt==DXGI_FORMAT_R32_UINT?4:0;
    if(!d.ib || !d.bytes) return false;
    ctx->IAGetVertexBuffers(0,1,d.vb.GetAddressOf(),&d.stride,&d.offset);
    if(!d.vb || d.stride<12 || d.stride>128 || d.stride%4) {
        unsupported|=1u<<which;
        return false;
    }
    Record* hit=nullptr;
    Record* spare=nullptr;
    for(auto& r:records) {
        if (r.which==which && r.draw.same(d)) {hit=&r;break;}
        if (r.which<0 || (r.phase==Phase::reject && r.frame+60<serial))
            spare=&r;
    }
    if(!hit) {
        if(!spare || !budget) return false;
        --budget;
        hit=spare;
        *hit=Record{};
        hit->draw=std::move(d);
        hit->which=which;
    }
    auto& r=*hit;
    r.frame=serial;
    if (r.phase==Phase::reject) return false;
    if (r.phase!=Phase::verified) {
        advance(ctx,r);
        if (r.phase==Phase::reject) {
            if (++attempts<=6) report("skipped candidate",r);
            r.staging.Reset();
            r.indices={};
            r.original={};
            return false;
        }
        if (r.phase!=Phase::verified) return false;
    }
    seen|=1u<<which;
    return armed && pose!=Pose{} && replace(ctx,r);
}
}

#include "dx11.hpp"
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <reshade.hpp>
#include <scssdk_telemetry.h>
#include <common/scssdk_telemetry_common_configs.h>
#include <common/scssdk_telemetry_truck_common_channels.h>
#include <bit>
#include <cassert>
#include <cstdlib>
#include <cstdio>
#include <io.h>
#include <fcntl.h>
#include <string>
#include "../road_trip_shift/visual.hpp"

using namespace t56;
static void check(bool valid,const char* message) {
    if(!valid) { std::fprintf(stderr,"FAIL: %s\n",message);std::exit(1); }
}
static void ok(HRESULT result,const char* name) {
    if(FAILED(result)) {
        std::fprintf(stderr,"FAIL: %s, HRESULT %08lx\n",name,(unsigned long)result);
        std::exit(1);
    }
}
static void print(const char* line){ std::puts(line); }

static void motionTest() {
    unsigned transitions=0;
    for(int a=-1;a<=6;++a)for(int b=-1;b<=6;++b)if(a!=b) {
        Motion m;
        check(m.update(a,0)==gate(a),"initial gear");
        check(m.update(b,10)==gate(a),"no jump on gear change");
        Pose prev=gate(a);
        for(unsigned t=1;t<=Motion::travel_ms;t++) {
            const auto v=m.update(b,10+t);
            check(v.x==prev.x || (v.z==0 && prev.z==0) || std::abs(v.x-prev.x)<.01f ||
                  std::abs(v.z-prev.z)<.01f,"H gate corner");
            check(v.x==std::round(v.x) || v.z==0,"no crossing a gate in gear");
            if(t==51) {
                auto interrupted=m;
                check(interrupted.update(a,10+t)==v,"interrupted shift");
                check(interrupted.at(10+t+Motion::travel_ms)==gate(a),"interrupted destination");
            }
            prev=v;
        }
        check(prev==gate(b),"shift end");++transitions;
    }
    std::printf("Motion: %u gate changes and interruptions passed\n",transitions);
}

static void dynamicsTest() {
    rts_visual::publish(100,true,1,2);
    check(rts_visual::read(101)==2,"RTS request");
    rts_visual::publish(272,true,1,2);
    check(rts_visual::read(281)==off,"stale request must expire");
    rts_visual::publish(300,true,1,0);
    check(rts_visual::read(301)==0,"neutral request");
    rts_visual::publish(302,false,1,0);
    check(rts_visual::read(303)==off,"disabled RTS");
    rts_visual::publish(305,true,1,1);
    check(rts_visual::read(306)==off,"same gear");
    for(int from=-1;from<=6;++from) for(int to=-1;to<=6;++to) if(from!=to) {
        Drive input{from,0,true,int8_t(to)};
        Dynamics d;
        d.update(Drive{from},100);
        const Pose initial=d.update(input,110);
        check(initial!=gate(from) && initial!=gate(to),"preselect before confirmation");
        for(unsigned delay:{15,32,94,175}) {
            auto m=d;
            const auto time=110+delay;
            auto p=m.update(input,time);
            check(p!=gate(to),"unconfirmed gear not seated");
            auto cancelled=m;
            check(cancelled.update(Drive{from},time)==p,"smooth cancellation");
            check(cancelled.update(Drive{from},time+90)==gate(from),"return after rejection");
            check(m.update(Drive{to},time)==p,"smooth confirmation");
            check(m.path.began+m.path.duration<=time+80,"confirmed shift shortens visual lag");
            check(m.update(Drive{to},time+170)==gate(to),"confirmed gear seated");
        }
        Dynamics automatic;
        check(automatic.update(Drive{from,0,false,int8_t(to)},150)==gate(from),"ignore H intent in D");
    }
    Dynamics idling;
    float peak=0;
    const Vec knob{pivot.x,-.398f,pivot.z};
    for(unsigned t=0;t<2000;t+=8) {
        auto p=idling.update(Drive{0,1150},t);
        const auto tip=Tilt(p).move(knob,1.f);
        peak=std::max(peak,std::abs(tip.x-knob.x));
    }
    check(peak>.00045f && peak<.00060f,"idle vibration amplitude");
    check(idling.update(Drive{0},2000)==Pose{},"stopped motor");
    check(idling.update({},2100)==Pose{} && idling.confirmed==off,"clear on pause");
    Dynamics shift;
    shift.update(Drive{1},100);
    shift.update(Drive{2},200);
    const auto kick=shift.update(Drive{2},200+Motion::travel_ms+16);
    check(kick.z>1 && kick.z<1.04f,"brief positive detent");
    check(shift.update(Drive{2},200+Motion::travel_ms+Dynamics::settle_ms)==gate(2),"detent settles");
    std::printf("H preview: 56 changes at 15/32/94/175 ms, rollback, timeout, auto, detent and idle peak %.3f mm passed\n",peak*1000);
}

// A small host verifies the compiled DLLs' public entry points.
static scs_telemetry_event_callback_t events[10]{};
static scs_telemetry_channel_callback_t gearCallback{},rpmCallback{},powerCallback{};
static scs_result_t addEvent(scs_event_t event,scs_telemetry_event_callback_t cb,scs_context_t) {
    check(event<10,"event index");events[event]=cb;return SCS_RESULT_ok;
}
static scs_result_t addChannel(scs_string_t name,scs_u32_t,scs_value_type_t,scs_u32_t,scs_telemetry_channel_callback_t cb,scs_context_t) {
    if (!std::strcmp(name,SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear)) gearCallback=cb;
    if (!std::strcmp(name,SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm)) rpmCallback=cb;
    if (!std::strcmp(name,SCS_TELEMETRY_TRUCK_CHANNEL_engine_enabled)) powerCallback=cb;
    return SCS_RESULT_ok;
}
static void controls(const char* type) {
    scs_named_value_t attrs[2]{};
    attrs[0].name=SCS_TELEMETRY_CONFIG_ATTRIBUTE_shifter_type;
    attrs[0].value.type=SCS_VALUE_TYPE_string;
    attrs[0].value.value_string.value=type;
    scs_telemetry_configuration_t cfg{SCS_TELEMETRY_CONFIG_controls,attrs};
    events[SCS_TELEMETRY_EVENT_configuration](SCS_TELEMETRY_EVENT_configuration,&cfg,nullptr);
}
static void engine(bool running,float rpm) {
    scs_value_t on{},revs{};
    on.type=SCS_VALUE_TYPE_bool;on.value_bool.value=running;
    revs.type=SCS_VALUE_TYPE_float;revs.value_float.value=rpm;
    check(powerCallback && rpmCallback,"engine telemetry registered");
    powerCallback(SCS_TELEMETRY_TRUCK_CHANNEL_engine_enabled,SCS_U32_NIL,&on,nullptr);
    rpmCallback(SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm,SCS_U32_NIL,&revs,nullptr);
}
// Confirmed gears observed when ATS left H mode during the Viper session.
constexpr std::array autoGears{1,2,3,4,3,5};
#if !defined(T56_REAL_HOST)
static unsigned callbackCount=0;
extern "C" {
__declspec(dllexport) bool ReShadeRegisterAddon(void*,uint32_t v) {return v==RESHADE_API_VERSION;}
__declspec(dllexport) void ReShadeUnregisterAddon(void*) {}
__declspec(dllexport) void ReShadeLogMessage(void*,int,const char* text) {print(text);}
__declspec(dllexport) void ReShadeRegisterEvent(reshade::addon_event,void* cb){check(cb,"add-on callback");++callbackCount;}
__declspec(dllexport) void ReShadeUnregisterEvent(reshade::addon_event,void* cb){check(cb,"add-on callback");--callbackCount;}
}
#endif
template<typename F> static F symbol(HMODULE m,const char* id) {
    auto p=GetProcAddress(m,id);check(p!=nullptr,id);return std::bit_cast<F>(p);
}
static HMODULE localModule(const wchar_t* name) {
    wchar_t file[MAX_PATH]{};
    auto len=GetModuleFileNameW(nullptr,file,MAX_PATH);
    check(len>0 && len<MAX_PATH,"exe path");
    std::wstring path(file);
    path.resize(path.find_last_of(L"\\/")+1);
    auto h=LoadLibraryExW((path+name).c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    check(h!=nullptr,"test module load");return h;
}
#ifdef T56_REAL_HOST
static HMODULE sdkHost{};
#endif
static void apiTest() {
    HMODULE reader=localModule(L"viper_t56_reader.dll");
    auto init=symbol<decltype(&scs_telemetry_init)>(reader,"scs_telemetry_init");
    auto done=symbol<decltype(&scs_telemetry_shutdown)>(reader,"scs_telemetry_shutdown");
    auto read=symbol<int(*)()>(reader,"T56ReadGearV1");
    auto query=symbol<void(*)(Drive*)>(reader,"T56ReadDriveV2");
    Drive state{};
    scs_telemetry_init_params_v100_t p{};
    p.common.log=[](scs_log_type_t,scs_string_t){};
    p.register_for_event=addEvent;p.register_for_channel=addChannel;
    p.common.game_id="eut2";
    check(init(SCS_TELEMETRY_VERSION_CURRENT,&p)==SCS_RESULT_unsupported,"ATS only");
    p.common.game_id="ats";
    check(init(SCS_TELEMETRY_VERSION_CURRENT,&p)==SCS_RESULT_ok && gearCallback,"register telemetry");
    auto event=[](scs_event_t e,const void* info=nullptr) {
        check(events[e]!=nullptr,"event missing");
        events[e](e,info,nullptr);
    };
    scs_named_value_t attrs[2]{};
    attrs[0].name="id";attrs[0].value.type=SCS_VALUE_TYPE_string;
    scs_telemetry_configuration_t cfg{"truck",attrs};
    auto car=[&](const char* id) {
        attrs[0].value.value_string.value=id;
        event(SCS_TELEMETRY_EVENT_configuration,&cfg);
    };
    auto publish=[&](int gear) {
        scs_value_t n{};n.type=SCS_VALUE_TYPE_s32;n.value_s32.value=gear;
        gearCallback("truck.engine.gear",SCS_U32_NIL,&n,nullptr);
        event(SCS_TELEMETRY_EVENT_frame_end);
        return read();
    };
    car("vehicle.dodge.vipergts_02");
    controls(SCS_SHIFTER_TYPE_hshifter);
    check(publish(1)==off,"paused until start");
    event(SCS_TELEMETRY_EVENT_started);
    engine(true,1150);
    publish(1);query(&state);
    check(state.rpm==1150 && state.h && state.gear==1,"reader H mode and RPM");
    engine(false,1150);publish(1);query(&state);
    check(state.rpm==0,"engine off overrides stale revs");
    engine(true,NAN);publish(1);query(&state);
    check(state.rpm==0,"nonfinite revs");
    engine(false,0);
    for(int g=-1;g<=6;g++) check(publish(g)==g,"gear handoff");
    check(publish(-2)==off && publish(7)==off,"invalid gears");
    car("vehicle.dodge.charger_70");check(publish(3)==off,"different vehicle");
    car("dodge.vipergts_02");check(publish(2)==2,"short Viper ID");
    event(SCS_TELEMETRY_EVENT_paused);check(read()==off,"pause");
    for (const char* type:{SCS_SHIFTER_TYPE_automatic,SCS_SHIFTER_TYPE_arcade}) {
        controls(type);
        check(publish(1)==off,"mode switch must not resume paused animation");
        event(SCS_TELEMETRY_EVENT_started);
        for(int g:autoGears) check(publish(g)==g,"automatic gears without shifter slot");
        query(&state);check(!state.h,"automatic mode cancels H input");
        event(SCS_TELEMETRY_EVENT_paused);
    }
    controls(SCS_SHIFTER_TYPE_hshifter);
    print("SCS simulation: automatic and arcade without an H slot passed");
#if defined(T56_REAL_HOST)
    sdkHost=reader;
    event(SCS_TELEMETRY_EVENT_started);
    check(publish(2)==2,"real graphics / simulated 2nd");
    (void)done;
#else
    // Load only the read-only export, never initialize RTS or any game-specific code.
    auto real=localModule(L"rts\\road_trip_shift.dll");
    check(symbol<int(*)()>(real,"RoadTripShiftT56IntentV1")()==off,"production bridge initially idle");
    check(!GetProcAddress(real,"TestSelect"),"no test entry in production");
    FreeLibrary(real);
    done();check(read()==off,"shutdown");
    auto gfx=localModule(L"viper_t56.addon64");
    auto start=symbol<bool(*)(HMODULE,HMODULE)>(gfx,"AddonInit");
    auto end=symbol<void(*)(HMODULE,HMODULE)>(gfx,"AddonUninit");
    auto self=GetModuleHandleW(nullptr);
    check(start(gfx,self) && callbackCount==4,"add-on registration");
    end(gfx,self);check(callbackCount==0,"add-on cleanup");
    FreeLibrary(gfx);FreeLibrary(reader);
    print("Mock SCS and ReShade hosts: both compiled modules loaded and unloaded");
#endif
}

// Read the entire vertex, including the lighting basis and the raw material
// attributes, so changes to stationary trim cannot hide behind unchanged XYZ.
struct Feedback { Vec xyz,normal,tangent; uint32_t raw[4]; float stamp; };
static_assert(sizeof(Feedback)==56 && offsetof(Feedback,stamp)==52);
struct Device {
    ComPtr<ID3D11Device> dev;
    ComPtr<Context> ctx;
    Buffer capture,readback;
    Buffer make(UINT size,UINT bind,const void* input=nullptr,bool stage=false) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=size;
        d.Usage=stage?D3D11_USAGE_STAGING:(input?D3D11_USAGE_IMMUTABLE:D3D11_USAGE_DEFAULT);
        d.BindFlags=bind;
        d.CPUAccessFlags=stage?D3D11_CPU_ACCESS_READ:0;
        D3D11_SUBRESOURCE_DATA data{input,0,0};
        Buffer buffer;
        ok(dev->CreateBuffer(&d,input?&data:nullptr,buffer.GetAddressOf()),"buffer");
        return buffer;
    }
    Device() {
#if defined(T56_REAL_HOST)
        ComPtr<IDXGIFactory2> factory;
        ok(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())),"headless factory");
        check(GetProcAddress(GetModuleHandleW(L"dxgi.dll"),"ReShadeRegisterAddon"),"local ReShade host");
        constexpr auto driver=D3D_DRIVER_TYPE_HARDWARE;
#else
        constexpr auto driver=D3D_DRIVER_TYPE_WARP;
#endif
        ok(D3D11CreateDevice(nullptr,driver,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
           dev.GetAddressOf(),nullptr,ctx.GetAddressOf()),"D3D11 device");
        // Numerical transform feedback only. No window or image.
        // A second stream deliberately uses a different offset and stride. Its
        // value at each index proves that substituting slot 0 preserves slot 1.
        constexpr char shader[]=R"(
            struct Vertex {
                float3 p:POSITION;
                float3 n:NORMAL;
                float3 t:TANGENT;
                uint4 raw:TEXCOORD1;
                float stamp:TEXCOORD0;
            };
            Vertex main(Vertex input) {return input;}
        )";
        ComPtr<ID3DBlob> code,errors;
        ok(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"main","vs_5_0",0,0,code.GetAddressOf(),errors.GetAddressOf()),"vertex shader");
        ComPtr<ID3D11VertexShader> vs;
        auto ptr=code->GetBufferPointer();auto sz=code->GetBufferSize();
        ok(dev->CreateVertexShader(ptr,sz,nullptr,vs.GetAddressOf()),"vertex shader object");
        ComPtr<ID3D11InputLayout> layout;
        D3D11_INPUT_ELEMENT_DESC elem[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TANGENT",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",1,DXGI_FORMAT_R32G32B32A32_UINT,0,36,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32_FLOAT,1,0,D3D11_INPUT_PER_VERTEX_DATA,0}
        };
        ok(dev->CreateInputLayout(elem,UINT(std::size(elem)),ptr,sz,layout.GetAddressOf()),"input layout");
        const D3D11_SO_DECLARATION_ENTRY desc[]={
            {0,"POSITION",0,0,3,0},{0,"NORMAL",0,0,3,0},{0,"TANGENT",0,0,3,0},
            {0,"TEXCOORD",1,0,4,0},{0,"TEXCOORD",0,0,1,0}
        };
        const UINT bytes=sizeof(Feedback);
        ComPtr<ID3D11GeometryShader> gs;
        ok(dev->CreateGeometryShaderWithStreamOutput(ptr,sz,desc,UINT(std::size(desc)),&bytes,1,D3D11_SO_NO_RASTERIZED_STREAM,
            nullptr,gs.GetAddressOf()),"stream output");
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->IASetInputLayout(layout.Get());ctx->VSSetShader(vs.Get(),nullptr,0);ctx->GSSetShader(gs.Get(),nullptr,0);
        capture=make(5000*bytes,D3D11_BIND_STREAM_OUTPUT);
        readback=make(5000*bytes,0,nullptr,true);
    }
    void start() {
        auto* out=capture.Get();const UINT zero=0;
        ctx->SOSetTargets(1,&out,&zero);
    }
    template<typename Fn>void collect(Fn compare) {
        ctx->SOSetTargets(0,nullptr,nullptr);
        ctx->CopyResource(readback.Get(),capture.Get());
        D3D11_MAPPED_SUBRESOURCE view{};
        ok(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&view),"stream readback");
        compare(static_cast<const Feedback*>(view.pData));
        ctx->Unmap(readback.Get(),0);
    }
    ~Device(){ctx->ClearState();ctx->Flush();}
};

struct Sample {
    std::vector<uint8_t> v;
    std::vector<uint32_t> indices;
    Buffer vb,ib,secondary;
    unsigned step=52,indexBytes=2;
    static constexpr unsigned originalOffset=4,firstIndex=2,ibOffset=4,minimum=5;
    static constexpr unsigned stampStep=4,stampOffset=12;
    unsigned prefix=3;
    int base{};
    void upload(Device& d) {
        base=int(prefix)-int(minimum);
        std::vector<float> marks(stampOffset/4+prefix+v.size()/step);
        for(unsigned i=0;i<marks.size();++i) marks[i]=float(i+1);
        secondary=d.make(UINT(marks.size()*4),D3D11_BIND_VERTEX_BUFFER,marks.data());
        std::vector<uint8_t> data(originalOffset+prefix*step+v.size());
        std::memcpy(data.data()+originalOffset+prefix*step,v.data(),v.size());
        vb=d.make(UINT(data.size()),D3D11_BIND_VERTEX_BUFFER,data.data());
        data.assign(ibOffset+(firstIndex+indices.size())*indexBytes,0);
        for(size_t i=0;i<indices.size();i++) {
            const uint32_t j=minimum+indices[i];
            std::memcpy(data.data()+ibOffset+(firstIndex+i)*indexBytes,&j,indexBytes);
        }
        ib=d.make(UINT(data.size()),D3D11_BIND_INDEX_BUFFER,data.data());
    }
    void bind(Context* ctx) {
        auto* v0=vb.Get();
        ctx->IASetVertexBuffers(0,1,&v0,&step,&originalOffset);
        auto* v1=secondary.Get();
        ctx->IASetVertexBuffers(1,1,&v1,&stampStep,&stampOffset);
        ctx->IASetIndexBuffer(ib.Get(),indexBytes==2?DXGI_FORMAT_R16_UINT:DXGI_FORMAT_R32_UINT,ibOffset);
    }
    void restored(Context* ctx) {
        Buffer b;UINT s,o;
        ctx->IAGetVertexBuffers(0,1,b.GetAddressOf(),&s,&o);
        check(b.Get()==vb.Get() && s==step && o==originalOffset,"restore original VB, stride and offset");
        ctx->IAGetVertexBuffers(1,1,b.ReleaseAndGetAddressOf(),&s,&o);
        check(b.Get()==secondary.Get() && s==stampStep && o==stampOffset,"restore second stream");
    }
    float stamp(size_t i) const {
        return float(stampOffset/4+prefix+indices[i]+1);
    }
};

struct ShadingCheck {
    size_t fixed{},moving{};
    float bootDrift{},rigidDrift{};
    void inspect(const Sample& s,unsigned piece,const Feedback* gpu) {
        const auto dot=[](Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        for(size_t k=0;k<s.indices.size();k++) {
            const auto* src=s.v.data()+s.indices[k]*s.step;
            const Vec p=read3(src);
            const float weight=piece==19?boot(p):float(included(piece,p));
            const auto& g=gpu[k];
            check(g.stamp==s.stamp(k),"secondary stream indexing");
            if(!weight) {
                check(!std::memcmp(src,&g,52),"stationary vertex data including shading changed");
                ++fixed;
            } else {
                ++moving;
                check(!std::memcmp(src+36,g.raw,16),"material attributes changed");
                auto n=read3(src+12),t=read3(src+24);
                check(std::abs(dot(g.normal,g.normal)-1.f)<.01f &&
                      std::abs(dot(g.tangent,g.tangent)-1.f)<.01f,"invalid normal or tangent");
                const float drift=std::abs(dot(g.normal,g.tangent)-dot(n,t));
                if(weight<1.f) bootDrift=std::max(bootDrift,drift);
                else rigidDrift=std::max(rigidDrift,drift);
            }
        }
    }
    void report() const {
        std::printf("GPU shading: %zu fixed references unchanged (52/52 bytes), %zu moving with untouched material. Max N.T delta rigid %.7f / leather %.7f\n",
                    fixed,moving,rigidDrift,bootDrift);
        check(fixed && moving && rigidDrift<.0001f,"rigid shading changed");
    }
};

// Check the actual leather surface. Verifying knob coordinates alone would
// miss a sharply folded triangle midway between the collar and the console.
static void checkBoot(const Sample& s,const Rig& rig) {
    auto dot=[](Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;};
    auto normal=[&](const std::vector<uint8_t>& bytes,size_t i) {
        auto point=[&](size_t k){return read3(bytes.data()+s.indices[k]*s.step);};
        const Vec a=point(i),b=point(i+1),c=point(i+2);
        const Vec u{b.x-a.x,b.y-a.y,b.z-a.z},v{c.x-a.x,c.y-a.y,c.z-a.z};
        return Vec{u.y*v.z-u.z*v.y,u.z*v.x-u.x*v.z,u.x*v.y-u.y*v.x};
    };
    std::vector<Vec> normals;
    for(size_t i=0;i<s.indices.size();i+=3) normals.push_back(normal(s.v,i));
    unsigned anchors=0,collar=0;
    for(size_t i=0;i<s.v.size();i+=s.step) {
        Vec p=read3(s.v.data()+i);
        const float r=std::hypot(p.x-pivot.x,p.z-pivot.z);
        if(p.y<=-.483f || r>=.043f){++anchors;check(boot(p)==0,"boot base must stay fixed");}
        if(p.y>=-.459f && r<=.014f){++collar;check(boot(p)==1,"boot collar must follow shaft");}
    }
    check(anchors==270 && collar==116,"boot anchor and collar selection");
    auto moved=s.v;
    float minArea=1,maxArea=1;
    unsigned worst=0;
    for(int from=-1;from<=6;++from) for(int to=-1;to<=6;++to) if(from!=to) {
        Dynamics m;
        m.update(Drive{from,1150},0);
        for(unsigned t=1;t<=300;++t) m.update(Drive{from,1150},t);
        for(unsigned t=0;t<=Motion::travel_ms+Dynamics::settle_ms;++t) {
            rig.bend(s.v,moved.data(),m.update(Drive{to,1150},301+t));
            unsigned turned=0;
            for(size_t j=0;j<normals.size();++j) {
                Vec n=normals[j],q=normal(moved,j*3);
                const float a=dot(n,n);
                if(a<1.e-20f) continue;
                const float ratio=std::sqrt(dot(q,q)/a);
                check(std::isfinite(ratio),"invalid boot area");
                minArea=std::min(minArea,ratio);
                maxArea=std::max(maxArea,ratio);
                if(dot(n,q)<=0) ++turned;
            }
            worst=std::max(worst,turned);
        }
    }
    std::printf("Boot: %zu triangles across all shifts, worst count turning >=90 degrees %u, area ratio %.3f..%.3f\n",
                normals.size(),worst,minArea,maxArea);
    check(!worst && minArea>.25f && maxArea<2.f,"excessive boot deformation");
}

static void frameTest(Device& d) {
    std::array<Sample,std::size(parts)> samples;
    for (size_t i=0;i<samples.size();i++) {
        const auto& spec=parts[i];auto& s=samples[i];
        s.v.resize(spec.vertices*52);
        check(std::fread(s.v.data(),1,s.v.size(),stdin)==s.v.size(),"model data");
        s.indices.resize(spec.indices);
        for(auto& j:s.indices){ uint16_t k;check(std::fread(&k,2,1,stdin)==1,"index data");j=k; }
        s.indexBytes=(i%2)?4:2;
        s.prefix=std::array<unsigned,5>{3,4096,16896,17600,55700}[i];
        s.upload(d);
    }
    for (size_t i=0;i<samples.size();i++) {
        const auto& spec=parts[i];const auto& s=samples[i];
        Rig test;
        check(test.identify(spec,s.v,s.step,s.indices),"offline mesh selection");
        if(spec.piece==19) checkBoot(s,test);
        std::vector<uint8_t> bad=s.v;
        put3(bad.data(),{5,5,5});
        check(!test.identify(spec,bad,s.step,s.indices),"reject unrelated geometry");
        std::vector<uint8_t> packed(16*spec.vertices);
        for(unsigned k=0;k<spec.vertices;k++) std::memcpy(packed.data()+k*16+4,s.v.data()+k*52,12);
        check(test.identify(spec,packed,16,s.indices) && test.xyz==4,"different position layout");
    }

    auto* ctx=d.ctx.Get();
    ShadingCheck lighting;
#if defined(T56_REAL_HOST)
    ComPtr<IDXGIDevice> graphics;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> parent;
    ComPtr<IDXGISwapChain1> sc;
    ok(d.dev.As(&graphics),"graphics interface");
    ok(graphics->GetAdapter(adapter.GetAddressOf()),"adapter");
    ok(adapter->GetParent(IID_PPV_ARGS(parent.GetAddressOf())),"parent factory");
    DXGI_SWAP_CHAIN_DESC1 descriptor{};
    descriptor.Width=64;descriptor.Height=64;
    descriptor.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
    descriptor.BufferCount=2;descriptor.SampleDesc.Count=1;
    descriptor.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    descriptor.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    descriptor.Scaling=DXGI_SCALING_STRETCH;
    // Not attached to any desktop, window or composition tree.
    ok(parent->CreateSwapChainForComposition(d.dev.Get(),&descriptor,nullptr,sc.GetAddressOf()),"offscreen composition");
    check(GetModuleHandleW(L"viper_t56.addon64"),"ReShade discovered add-on");
    unsigned success=0;
    const auto step=[&](int gear,bool verify) {
        Vec tip{};
        ok(sc->Present(0,0),"offscreen present");
        for(unsigned i=0;i<samples.size();i++) {
            auto& s=samples[i];
            s.bind(ctx);
            d.start();
            ctx->DrawIndexed(parts[i].indices,s.firstIndex,s.base);
            s.restored(ctx);
            d.collect([&](const Feedback* gpu) {
                if(parts[i].piece==34) tip=gpu[0].xyz;
                lighting.inspect(s,parts[i].piece,gpu);
                if(!verify) return;
                for(size_t k=0;k<s.indices.size();k++) {
                    auto p=read3(s.v.data()+s.indices[k]*52);
                    unsigned piece=parts[i].piece;
                    const float weight=piece==19?boot(p):float(included(piece,p));
                    const auto expected=weight==0 || gear==0?p:Tilt(gate(gear)).move(p,weight);
                    check(samePoint(gpu[k].xyz,expected,1.e-6f),"real ReShade graphics output");
                    ++success;
                }
            });
        }
        return tip;
    };
    auto publishGear=[](int gear) {
        scs_value_t n{};
        n.type=SCS_VALUE_TYPE_s32;n.value_s32.value=gear;
        gearCallback("truck.engine.gear",SCS_U32_NIL,&n,nullptr);
        events[SCS_TELEMETRY_EVENT_frame_end](SCS_TELEMETRY_EVENT_frame_end,nullptr,nullptr);
    };
    auto shift=[&](int gear) {
        publishGear(gear);
        step(gear,false);
        Sleep(Motion::travel_ms+Dynamics::settle_ms+24);
        step(gear,true);
    };
    for (int i=0;i<12;i++) step(2,i>=10);
    for (int gear:{0,1,2,3,4,5,6,0,-1,0,5,2}) shift(gear);
    events[SCS_TELEMETRY_EVENT_paused](SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);
    step(0,true);
    std::printf("Real ReShade host and add-on, simulated SCS gears 1-6, N, R, 5 to 2 and pause: %u references passed\n",success);
    success=0;
    controls(SCS_SHIFTER_TYPE_automatic);
    events[SCS_TELEMETRY_EVENT_started](SCS_TELEMETRY_EVENT_started,nullptr,nullptr);
    publishGear(autoGears.front());
    // Let ReShade rediscover all five draw calls after the settings menu.
    for (int i=0;i<12;i++) step(autoGears.front(),i>=10);
    for (size_t i=1;i<autoGears.size();++i) shift(autoGears[i]);
    std::printf("Real ReShade after pause, simulated automatic 1,2,3,4,3,5 without H slot: %u references passed\n",success);
    auto publisher=localModule(L"road_trip_shift.dll");
    auto selectGear=symbol<void(*)(int,int)>(publisher,"TestSelect");
    selectGear(5,6);
    step(5,true); // A stale request must not affect automatic mode.
    selectGear(5,5);
    controls(SCS_SHIFTER_TYPE_hshifter);
    shift(1);
    auto one=step(1,true);
    selectGear(1,2);
    auto early=step(1,false);
    check(early.z>one.z+.0005f && early.z<one.z+.012f,"GPU moves toward second before SCS confirms");
    Sleep(20);
    selectGear(2,2);
    shift(2);
    auto two=step(2,true);
    selectGear(2,1);
    check(step(2,false).z<two.z-.0005f,"GPU starts unconfirmed return");
    selectGear(2,2);
    step(2,false);
    Sleep(110);
    step(2,true);
    FreeLibrary(publisher);
    engine(true,1150);publishGear(2);
    float peak=0;
    for(int n=0;n<28;++n) {
        Sleep(9);
        auto current=step(2,false);
        peak=std::max(peak,std::abs(current.x-two.x));
    }
    check(peak>.00015f && peak<.0009f,"hardware idle motion");
    engine(false,1150);publishGear(2);
    step(2,true);
    std::printf("Hardware H preview %.2f mm before confirmation, rejection, automatic isolation, idle %.3f mm and stop passed\n",
                (early.z-one.z)*1000,peak*1000);
    symbol<decltype(&scs_telemetry_shutdown)>(sdkHost,"scs_telemetry_shutdown")();
    FreeLibrary(sdkHost);
#else
    Renderer renderer(print);
    auto oneDraw=[&](int i) {
        auto& s=samples[i];s.bind(ctx);
        const bool changed=renderer.draw(ctx,candidate(parts[i].indices),s.firstIndex,s.base);
        if (!changed) ctx->DrawIndexed(parts[i].indices,s.firstIndex,s.base);
        s.restored(ctx);
        return changed;
    };
    auto warm=[&](int count) {
        for(int frame=0;frame<24;frame++) {
            renderer.begin(2,frame*16);
            for(int i=0;i<count;i++) check(!oneDraw(i),"partial match must pass through");
            ctx->Flush();
            // The test may wait for WARP. The actual add-on only probes with DO_NOT_WAIT.
            d.collect([](const Feedback*){});
        }
    };
    warm(4);check(!renderer.ready(),"incomplete group must stay stock");
    for(unsigned frame=0;frame<32 && !renderer.ready();frame++) {
        renderer.begin(2,500+frame*16);
        for(int i=0;i<5;i++) oneDraw(i);
        ctx->Flush();d.collect([](const Feedback*){});
    }
    check(renderer.ready(),"all five groups verified");
    unsigned outputs=0, stationary=0;
    uint64_t now=2000;
    for (int gear:{0,1,2,3,4,5,6,0,-1,0}) {
        for(int phase=0;phase<=2;++phase) {
            renderer.begin(gear,now);
            for(int i=0;i<5;i++) {
                auto& s=samples[i];d.start();
                bool changed=oneDraw(i);
                if (phase==2) check(changed==(gear!=0),"gear activates only on non-neutral pose");
                d.collect([&](const Feedback* gpu) {
                    lighting.inspect(s,parts[i].piece,gpu);
                    if (phase!=2) return;
                    for(size_t k=0;k<s.indices.size();k++) {
                        const Vec p=read3(s.v.data()+s.indices[k]*52);
                        const auto piece=parts[i].piece;
                        const float weight=piece==19?boot(p):float(included(piece,p));
                        const Vec expected=weight==0 || gear==0 ? p : Tilt(gate(gear)).move(p,weight);
                        check(samePoint(gpu[k].xyz,expected,1.e-6f),"numerical vertex output");
                        if(weight==0){check(!std::memcmp(&gpu[k].xyz,&p,sizeof p),"unrelated vertices");++stationary;}
                        ++outputs;
                    }
                });
            }
            if(phase==2 && gear!=0) check(renderer.drawn()==all_parts,"complete shift");
            now+=105;
        }
    }
    renderer.begin(off,now);
    check(!renderer.ready() && !oneDraw(0),"off restores stock geometry");
    std::printf("WARP: %u index references verified, %u fixed, 16/32-bit indices and nonzero offsets passed\n",outputs,stationary);
#endif
    lighting.report();
}
int main() {
    _setmode(_fileno(stdin),_O_BINARY);
    motionTest();
    dynamicsTest();
    apiTest();
    Device d;
    frameTest(d);
    print("PASS");
}

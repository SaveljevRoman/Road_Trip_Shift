// Standalone DX11 color check. Uses an unattached composition surface.
// No window, game access, screen capture, image output or live config changes.
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <reshade.hpp>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <fcntl.h>
#include <io.h>

using Microsoft::WRL::ComPtr;
namespace api=reshade::api;
static void check(bool valid,const char* label) {
    if(!valid) {std::fprintf(stderr,"FAIL: %s\n",label);std::exit(1);}
}
template<class T> T proc(HMODULE dll,const char *name) {
    auto address=GetProcAddress(dll,name);
    check(address!=nullptr,name);
    return std::bit_cast<T>(address);
}
int main() {
    _setmode(_fileno(stdin),_O_BINARY);
    std::setvbuf(stdout,nullptr,_IONBF,0);
    UINT w=0,h=0;
    check(std::fread(&w,4,1,stdin)==1 && std::fread(&h,4,1,stdin)==1 &&
          w>0 && w<=8192 && h>0 && h<=4320,"dimensions");
    std::vector<uint32_t> pixels(size_t(w)*h);
    check(std::fread(pixels.data(),4,pixels.size(),stdin)==pixels.size(),"input frame");
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    check(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
          nullptr,0,D3D11_SDK_VERSION,device.GetAddressOf(),nullptr,ctx.GetAddressOf())),"D3D11");
    ComPtr<IDXGIDevice> graphics;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    check(SUCCEEDED(device.As(&graphics)) && SUCCEEDED(graphics->GetAdapter(&adapter)) &&
          SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&factory))),"factory");
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width=w; d.Height=h; d.Format=DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count=1;
    d.Scaling=DXGI_SCALING_STRETCH;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount=3;d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> swap;
    if(FAILED(factory->CreateSwapChainForComposition(device.Get(),&d,nullptr,&swap))) {
        d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check(SUCCEEDED(factory->CreateSwapChainForComposition(device.Get(),&d,nullptr,&swap)),"composition");
    }
    ComPtr<IDXGISwapChain3> sc3;
    check(SUCCEEDED(swap.As(&sc3)) && SUCCEEDED(sc3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)),"SDR");
    std::printf("DX11 %ux%u BGRA8 SDR flip=%u\n",w,h,unsigned(d.SwapEffect));
    ComPtr<ID3D11Texture2D> back,src,cpu;
    check(SUCCEEDED(swap->GetBuffer(0,IID_PPV_ARGS(&back))),"get surface");
    D3D11_TEXTURE2D_DESC t{};
    back->GetDesc(&t);t.MiscFlags=0;t.BindFlags=0;t.Usage=D3D11_USAGE_DEFAULT;
    D3D11_SUBRESOURCE_DATA data{pixels.data(),4*w,0};
    check(SUCCEEDED(device->CreateTexture2D(&t,&data,&src)),"upload");
    t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(SUCCEEDED(device->CreateTexture2D(&t,nullptr,&cpu)),"readback");
    auto compare=[&](const char* label) {
        ctx->CopyResource(cpu.Get(),back.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        check(SUCCEEDED(ctx->Map(cpu.Get(),0,D3D11_MAP_READ,0,&m)),"map");
        unsigned changed=0,alpha=0,maxDelta=0,x0=w,y0=h,x1=0,y1=0;
        for(unsigned y=0;y<h;++y) {
            const auto* row=reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(m.pData)+m.RowPitch*y);
            for(unsigned x=0;x<w;++x) {
                const uint32_t a=pixels[y*w+x],b=row[x];
                if((a^b)&0xff000000u) ++alpha;
                if(!((a^b)&0xffffff)) continue;
                ++changed;x0=std::min(x,x0);x1=std::max(x,x1);y0=std::min(y,y0);y1=std::max(y,y1);
                for(int bit=0;bit<=16;bit+=8)
                    maxDelta=std::max(maxDelta,unsigned(std::abs(int(a>>bit&255)-int(b>>bit&255))));
            }
        }
        ctx->Unmap(cpu.Get(),0);
        std::printf("%s: %u/%zu RGB different, max delta %u, alpha different %u",label,changed,pixels.size(),maxDelta,alpha);
        if(changed) std::printf(", bounds %u,%u-%u,%u",x0,y0,x1,y1);
        std::puts("");
        return changed;
    };
    ctx->CopyResource(back.Get(),src.Get());
    check(compare("native")==0,"baseline");
    // Load the public effect runtime API in this test only, without hooking the system DXGI.
    SetEnvironmentVariableW(L"RESHADE_DISABLE_GRAPHICS_HOOK",L"1");
    wchar_t file[MAX_PATH]{};
    check(GetFullPathNameW(L"ReShade64.dll",MAX_PATH,file,nullptr)>0,"library path");
    auto module=LoadLibraryExW(file,nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    check(module!=nullptr,"ReShade64");
    auto create=proc<decltype(&reshade::create_effect_runtime)>(module,"ReShadeCreateEffectRuntime");
    auto update=proc<decltype(&reshade::update_and_present_effect_runtime)>(module,"ReShadeUpdateAndPresentEffectRuntime");
    auto destroy=proc<decltype(&reshade::destroy_effect_runtime)>(module,"ReShadeDestroyEffectRuntime");
    api::effect_runtime* rt=nullptr;
    char config[MAX_PATH]{};
    const auto len=GetFullPathNameA("ReShade.ini",MAX_PATH,config,nullptr);
    check(len>0 && len<MAX_PATH,"config path");
    check(create(api::device_api::d3d11,device.Get(),ctx.Get(),swap.Get(),config,&rt) && rt,"effect runtime");
    auto draw=[&](const char* label) {
        ctx->CopyResource(back.Get(),src.Get());
        update(rt);
        return compare(label);
    };
    draw("startup");
    // Let ReShade finish its asynchronous technique upload and fade its banner.
    for (unsigned i=0;i<16;++i) {
        Sleep(25);
        ctx->CopyResource(back.Get(),src.Get());
        update(rt);
    }
    Sleep(8000);
    draw("warm");
    unsigned effects=0;
    rt->enumerate_techniques(nullptr,[&](api::effect_runtime*,api::effect_technique){++effects;});
    std::printf("ReShade techniques: %u, effects switch: %d\n",effects,int(rt->get_effects_state()));
    draw("steady");
    rt->set_effects_state(false);
    draw("FX disabled");
    destroy(rt);
    return 0;
}

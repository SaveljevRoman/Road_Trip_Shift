#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static bool pressed_keys[256],focused=true;
static SHORT simulated_key(int key){return pressed_keys[key]?SHORT(0x8000):0;}
static DWORD simulated_window(HWND,DWORD *pid){
    if(pid)*pid=focused?GetCurrentProcessId():0;
    return GetCurrentThreadId();
}
#define GetAsyncKeyState simulated_key
#define GetWindowThreadProcessId simulated_window
#include "road_trip_shift.cpp"
#undef GetAsyncKeyState
#undef GetWindowThreadProcessId
#include <cassert>
#include "signature-tests.h"

static float stock_value(void *ptr){return *static_cast<float*>(ptr);}
static void test_cruise() {
    // Synthesise a stock CMP followed by SETE. Never run the game image.
    auto page=(unsigned char*)VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE);
    assert(page);
    base=(uintptr_t)page;thunks=page;thunk_memory.capacity=2048;
    unsigned char actor[0x210]={};
    const unsigned char variants[][7]={{0x80,0xB9,4,2,0,0,0},{0x80,0xB8,4,2,0,0,0},{0x44,0x38,0xB1,4,2,0,0}};
    using Probe=int(*)(void*);
    Probe probes[3];
    for(unsigned v=0;v<3;v++){
        auto q=page+2048+64*v;
        probes[v]=(Probe)q;
        if(v==1){*q++=0x48;*q++=0x89;*q++=0xC8;}
        if(v==2){*q++=0x41;*q++=0x56;*q++=0x45;*q++=0x31;*q++=0xF6;}
        auto site=q;
        memcpy(q,variants[v],7);q+=7;
        *q++=0x0F;*q++=0x94;*q++=0xC0;
        if(v==2){*q++=0x41;*q++=0x5E;}
        *q++=0x0F;*q++=0xB6;*q++=0xC0;*q++=0xC3;
        assert(add_cruise_compare((uint32_t)(site-page)));
        auto &patch=patches[v];
        assert(patch.replacement[0]==0xE9 && patch.n==7);
        assert(write_code(site,patch.replacement,7));patch.live=true;
    }
    float selected=roadtrip::economy_mode;
    original_reader=stock_value;adaptive_var=&selected;
    patched=enabled=power_device_registered=true;
    power_input_activity(1,nullptr);
    automatic=true;paused=false;kick_key=VK_LMENU;
    keyboard_binding={{0x11},true};brake_binding={{0x1f},true};
    const auto layout=GetKeyboardLayout(0);
    const unsigned w=MapVirtualKeyExW(0x11,MAPVK_VSC_TO_VK_EX,layout);
    assert(w && w<256);
    int axis=-1;
    auto frame=[&](bool gas,bool alt,bool expect,bool stop=false) {
        pressed_keys[w]=gas;pressed_keys[VK_LMENU]=alt;
        frame_start(0,nullptr,nullptr);
        brake_sample=speed_valid=true;brake=stop?1:0;speed=20;
        frame_end(0,nullptr,nullptr);
        scs_input_event_t event{};
        unsigned count=0;
        while(power_input_event(&event,0,nullptr)==SCS_RESULT_ok){
            assert(++count<=2);
            if(!event.input_index)axis=(int)event.value_float.value;
            else assert(false);
        }
        assert(axis==int(expect) && count<=1);
        assert(read_mode(&selected)==(expect?roadtrip::high_power:selected));
        assert(power_read==expect);
        for(auto probe:probes) {
            actor[0x204]=0;assert(probe(actor)==1);
            actor[0x204]=1;assert(probe(actor)==int(expect));
        }
    };
    for(float setting:{10.f,3.f,roadtrip::high_power}){
        selected=setting;
        frame(false,false,false);
        frame(true,false,false);frame(false,false,false);frame(true,false,false);
        frame(true,true,true);frame(true,true,true);
        frame(true,false,false);frame(false,false,false);
        frame(true,true,true);frame(false,true,false);frame(false,false,false);
        frame(false,true,false);frame(true,true,true);frame(true,true,false,true);
        frame(false,false,false);frame(true,true,true);
        power_axis_until=0;assert(read_mode(&selected)==selected);
        for(auto probe:probes)assert(probe(actor)==0);
        activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);assert(current()==Idle);
        activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);
        frame(true,true,false);frame(false,false,false);
        frame(true,true,true);focused=false;frame(true,true,false);
        focused=true;frame(true,true,false);frame(false,false,false);
        power_input_activity(0,nullptr);frame(true,true,false);
        power_input_activity(1,nullptr);frame(true,true,false);frame(false,false,false);
        pressed_keys[VK_CONTROL]=pressed_keys[VK_F8]=true;
        frame(false,false,false);assert(!editing);
        pressed_keys[VK_CONTROL]=pressed_keys[VK_F8]=false;
    }
    assert(restore());
    for(unsigned i=0;i<3;i++)assert(!memcmp(page+patches[i].rva,variants[i],7));
    assert(thunk_memory.reset());
    base=patch_count=0;adaptive_var=nullptr;original_reader=nullptr;
    power_input_activity(0,nullptr);power_device_registered=false;kick_key=0;
    puts("PASS: W + Alt, double W then Alt, brake, release, pause, expiry, full SDK axis, High Power, 3 cruise comparisons and restoration");
}
static scs_result_t SCSAPIFUNC verify_device(const scs_input_device_t *device){
    assert(device->type==SCS_INPUT_DEVICE_TYPE_semantical && device->input_count==1);
    assert(!strcmp(device->inputs[0].name,"aforward") && device->inputs[0].value_type==SCS_VALUE_TYPE_float);
    return SCS_RESULT_ok;
}
int wmain(int argc,wchar_t **argv) {
    scs_input_init_params_v100_t api{};
    api.common.game_id="ats";api.register_device=verify_device;
    assert(scs_input_init(SCS_INPUT_VERSION_1_00,&api)==SCS_RESULT_ok);
    scs_input_shutdown();
    test_signature_resolution();test_cruise();
    assert(argc==1 || argc==2);
    if(argc==2) {
        // Map PE sections as resources: no game code, imports or entrypoint run.
        HMODULE image=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_AS_IMAGE_RESOURCE|LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE);
        assert(image);uintptr_t mapped=(uintptr_t)image&~(uintptr_t)3;
        assert(validate_sites(mapped));
        roadtrip::BrakeSites brake_sites;assert(roadtrip::resolve_brake_sites(mapped,brake_sites));
        roadtrip::HudSites hud;assert(roadtrip::resolve_hud_sites(mapped,hud));
        std::puts("PASS: native HUD keyed show/expiry and live root signatures validated against the installed ATS image (not executed).");
        FreeLibrary(image);
        std::puts("PASS: 18 gearbox sites and the player wheel brake site validated against the installed ATS image.");
    } else std::puts("SKIP: native addresses vs game image (no GameExe supplied).");

    roadtrip::Controls c;
    assert(!c.kickdown(true,true,true,true));
    assert(!c.kickdown(true,false,true,true));
    assert(c.kickdown(true,true,true,true));
    assert(!c.kickdown(false,true,true,true));
    assert(!c.kickdown(true,true,true,true));
    assert(!c.kickdown(true,false,true,true));
    assert(!c.kickdown(true,true,true,false));
    auto press=[&](int t,bool held){return c.brake.update(t,held,true,300);};
    assert(!press(0,true) && !press(1,false));
    assert(!press(5,true) && !press(10,false));
    assert(press(305,true) && press(900,true) && !press(950,false));
    assert(!press(1000,true) && !press(1030,false) && !press(1301,true));
    float stock=1.1f;original_brake_reader=stock_value;brake_actor=42;
    assert(read_brake_intensity(&stock,42)==2.f && read_brake_intensity(&stock,43)==stock);
    reset_controls();assert(read_brake_intensity(&stock,42)==stock);
    wchar_t path[MAX_PATH],name[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,path) && GetTempFileNameW(path,L"rts",0,name));
    ini=name;
    assert(WritePrivateProfileStringW(L"input",L"power_modifier_vk",L"164",name));
    load_settings();assert(!kick_key);
    assert(save_key(VK_LMENU));load_settings();assert(kick_key==VK_LMENU);
    assert(save_key(VK_RMENU));load_settings();assert(kick_key==VK_RMENU);
    assert(save_key(0));load_settings();assert(!kick_key);
    editing=waiting=true;pressed_keys[VK_LMENU]=true;
    capture();assert(!kick_key && waiting);
    pressed_keys[VK_LMENU]=false;capture();assert(!waiting);
    pressed_keys[VK_LMENU]=true;capture();assert(kick_key==VK_LMENU && !editing);
    pressed_keys[VK_LMENU]=false;editing=true;capture();
    pressed_keys[VK_ESCAPE]=true;capture();assert(!editing && kick_key==VK_LMENU);
    pressed_keys[VK_ESCAPE]=false;editing=true;capture();
    pressed_keys[VK_DELETE]=true;capture();assert(!editing && !kick_key);
    DeleteFileW(name);
    assert(conflict(VK_F8) && conflict('W') && conflict('S') && !conflict(VK_LMENU));
    puts("PASS: manual/auto transitions, blocked input, double brake + owner, binding changes and legacy INI");
    return 0;
}

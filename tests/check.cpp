#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static bool pressed_keys[256],focused=true;
static SHORT simulated_key(int key){return pressed_keys[key]?SHORT(0x8000):0;}
static DWORD simulated_window(HWND,DWORD *pid){
    if(pid)*pid=focused?GetCurrentProcessId():0;
    return GetCurrentThreadId();
}
static unsigned layout_calls=0;
static UINT tracked_map(UINT scan,UINT method,HKL layout){
    ++layout_calls;return MapVirtualKeyExW(scan,method,layout);
}
#define MapVirtualKeyExW tracked_map
#define GetAsyncKeyState simulated_key
#define GetWindowThreadProcessId simulated_window
#include "ats/native_hud.h"
namespace roadtrip {
struct TestHud : NativeHud {
    unsigned messages=0;
    uintptr_t manager() const {return 1;}
    char last[256]{};
    bool show(uintptr_t,const char *text){
        ++messages;
        lstrcpynA(last,text,sizeof last);
        return true;
    }
    void expire(uintptr_t){}
};
}
#define NativeHud TestHud
#include "road_trip_shift.cpp"
#undef NativeHud
#undef MapVirtualKeyExW
#undef GetAsyncKeyState
#undef GetWindowThreadProcessId
#include <cassert>
#include "signature-tests.h"


static float stock_value(void *ptr){return *static_cast<float*>(ptr);}
// Drive the actual keyboard, telemetry, owner and wheel-reader paths together.
// The synthetic wheel has the same owner slot used by brake_reader_stub.
static void test_brake_input(unsigned char *code,uintptr_t player){
    unsigned char probe[]={
        0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xfa, // save RDI, RDI = wheel
        0xe8,0,0,0,0,0x48,0x83,0xc4,0x20,0x5f,0xc3
    };
    auto target=brake_reader_stub();assert(target);
    int32_t rel=int32_t(target-(code+13));memcpy(probe+9,&rel,4);
    memcpy(code,probe,sizeof probe);
    auto wheel_value=(float(*)(float*,uintptr_t*))code;
    uintptr_t wheel[]={0,0,player},other[]={0,0,player+8};
    float stock=1.f;
    original_brake_reader=stock_value;brake_hook_ready=true;
    const auto key=MapVirtualKeyExW(0x1f,MAPVK_VSC_TO_VK_EX,GetKeyboardLayout(0));
    assert(key && key<256 && foreground && brake_binding.valid && interval==300);
    auto check=[&](uint64_t t,bool held,float axis,bool boosted){
        pressed_keys[key]=held;
        frame_start(0,nullptr,nullptr);
        scs_value_t raw{};raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=axis;
        sample("",0,&raw,(void*)1);
        update_outputs(t);
        const float got=wheel_value(&stock,wheel);
        assert(brake_actor.load()==(boosted?player:0));
        assert(got==(boosted?brake_tenths.load()/10.f:stock));
        assert(wheel_value(&stock,other)==stock && stock==1.f);
        return got;
    };
    for(int value:{10,30}){
        brake_tenths=value;
        reset_controls();
        check(0,false,0,false);
        const float single=check(10,true,.1f,false);
        for(unsigned t=20;t<=2010;t+=10)check(t,true,1,false);
        check(2030,false,.7f,false);
        check(2400,true,.2f,false);
        check(2490,false,.1f,false);
        const float twice=check(2590,true,.3f,true);
        check(3690,true,1,true);
        const float released=check(3700,false,.8f,false);
        check(3800,false,0,false);
        check(3850,true,.5f,false);check(3900,false,0,false);
        check(4151,true,1,false); // 301 ms between presses
        check(4200,false,0,false);
        printf("PASS: wheel (stock %.1f, plugin %.1f) single %.1f, double %.1f, released %.1f\n",
               stock,value/10.f,single,twice,released);
    }
    reset_controls();brake_hook_ready=false;brake_tenths=default_brake;
}

// Extract the physical keys used by the virtual lever without simulating
// the game's short/long button timing.
static const char gear_profile[]=
    "mix gearup `short_press(keyboard.lshift?0) || keyboard.rshift?0 | semantical.gearup?0`\n"
    "mix geardown `short_press(keyboard.lctrl?0) || keyboard.rctrl?0 | semantical.geardown?0`\n"
    "mix gear0 `keyboard.n?0 | semantical.gear0?0`\n";
static void test_lever_bindings(){
    using roadtrip::parse_keyboard_binding;
    const auto up=parse_keyboard_binding(gear_profile,"gearup");
    const auto lower=parse_keyboard_binding(gear_profile,"geardown");
    const auto n=parse_keyboard_binding(gear_profile,"gear0");
    assert(up.valid && up.scans==std::vector<unsigned>({0x2a,0x36}));
    assert(lower.valid && lower.scans==std::vector<unsigned>({0x1d,0xe01d}));
    assert(n.valid && n.scans==std::vector<unsigned>({0x31}));
    for(auto line:{"unbound","semantical.gearup?0","keyboard.u?0 | semantical.geardown?0",
                   "long_press(keyboard.u?0)","modifier(ctrl_only, keyboard.u?0)",
                   "keyboard.u?0 ||| keyboard.j?0","short_press(keyboard.u?0) | unknown",
                   "short_press(keyboard.u?0, 1000)","keyboard.u?0 || "})
        assert(!parse_keyboard_binding(std::string("mix gearup `")+line+"`","gearup").valid);
    assert(!parse_keyboard_binding(std::string(gear_profile)+gear_profile,"gear0").valid);
    assert(!parse_keyboard_binding("mix dforward `short_press(keyboard.w?0)`").valid);
    assert(!parse_keyboard_binding("mix dbackward `keyboard.s?0 || keyboard.j?0`","dbackward").valid);
    puts("PASS: profile lever keys, physical alternatives, unsupported and missing mixes fail closed");
}

static HANDLE binding_started,binding_finish,binding_second;
static std::atomic<int> binding_round{0};
static void test_late_profile(){
    binding_started=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    binding_finish=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    binding_second=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    assert(binding_started && binding_finish && binding_second);
    assert(binding_worker.start({},[](roadtrip::BindingSource &){
        const bool old=++binding_round==1;
        SetEvent(old?binding_started:binding_second);
        assert(WaitForSingleObject(binding_finish,2000)==WAIT_OBJECT_0);
        ResetEvent(binding_finish);
        return profile_bindings(old?gear_profile:"mix gearup `keyboard.u?0`\n");
    }));
    apply_bindings(profile_bindings(gear_profile));
    assert(lever_key(VK_LSHIFT));
    binding_worker.request();
    assert(WaitForSingleObject(binding_started,2000)==WAIT_OBJECT_0);
    reload_bindings=true;refresh_keys(5000);
    const bool removed=!lever_key(VK_LSHIFT);
    SetEvent(binding_finish);
    assert(WaitForSingleObject(binding_second,2000)==WAIT_OBJECT_0);
    refresh_keys(5001);
    const bool discarded=!lever_key(VK_LSHIFT);
    SetEvent(binding_finish);
    for(int i=0;i<200 && !lever_key('U');++i){Sleep(5);refresh_keys(5002);}
    assert(binding_worker.stop(2000) && lever_key('U') && !lever_key(VK_LSHIFT));
    // Stall the loader across shutdown. No second thread may start for
    // this worker until the old one has left the loader and released it.
    ResetEvent(binding_started);ResetEvent(binding_finish);
    auto blocked=[](roadtrip::BindingSource &){
        SetEvent(binding_started);assert(WaitForSingleObject(binding_finish,2000)==WAIT_OBJECT_0);
        return roadtrip::BindingLoad{};
    };
    assert(binding_worker.start({},blocked));binding_worker.request();
    assert(WaitForSingleObject(binding_started,2000)==WAIT_OBJECT_0);
    assert(!binding_worker.stop(0));
    const bool duplicated=binding_worker.start({},blocked);
    SetEvent(binding_finish);
    assert(binding_worker.stop(2000));
    for(unsigned i=0;i<200 && binding_worker.live_threads;i++)Sleep(5);
    assert(!binding_worker.live_threads);
    assert(!duplicated);
    assert(binding_worker.start({},blocked) && binding_worker.stop(2000));
    CloseHandle(binding_started);CloseHandle(binding_finish);CloseHandle(binding_second);
    assert(removed && discarded);
    puts("PASS: delayed profile A cannot re-enable old gear keys while B is loading");
}
static void test_remapped_lever(){
    keyboard_layout=GetKeyboardLayout(0);
    const std::string inputs="mix dforward `keyboard.w?0`\nmix dbackward `keyboard.s?0`\n";
    apply_bindings(profile_bindings(inputs+gear_profile));
    assert(lever_key(VK_LSHIFT) && lever_key(VK_RSHIFT) && lever_key(VK_LCONTROL) && lever_key('N'));
    lever.tap=1;lever.ready=true;
    apply_bindings(profile_bindings(inputs+
        "mix gearup `keyboard.u?0 | semantical.gearup?0`\n"
        "mix geardown `keyboard.j?0 | semantical.geardown?0`\n"
        "mix gear0 `keyboard.m?0 | semantical.gear0?0`\n"));
    assert(!lever.tap && !lever.ready);
    assert(!lever_key(VK_LSHIFT) && !lever_key(VK_LCONTROL) && !lever_key('N'));
    assert(lever_key('U') && lever_key('J') && lever_key('M'));
    assert(!lever_key(VK_LMENU));
    apply_bindings(profile_bindings(inputs));
    assert(!lever_key(VK_LSHIFT) && !lever_key('N') && !lever_key('U'));
    apply_bindings(profile_bindings(inputs+gear_profile));
    puts("PASS: live remap U/J/M, no old or guessed lever keys, clear pending tap");
}
#include "h-tests.h"
#include "cruise-tests.h"

static void test_cruise() {
    // Synthesise a stock CMP followed by SETE. Never run the game image.
    auto page=(unsigned char*)VirtualAlloc(nullptr,4096,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE);
    assert(page);
    base=(uintptr_t)page;thunks=page;thunk_memory.capacity=2048;thunk_memory.allocated_bytes+=2048;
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
    shifter=Shifter::Automatic;paused=false;kick_key=VK_LMENU;
    keyboard_binding={{0x11},true};brake_binding={{0x1f},true};
    const auto layout=GetKeyboardLayout(0);
    const unsigned w=MapVirtualKeyExW(0x11,MAPVK_VSC_TO_VK_EX,layout);
    assert(w && w<256);
    int axis=-1,pedal=-1;
    Shifter expected=Shifter::Unknown;
    auto frame=[&](bool gas,bool alt,bool expect,bool stop=false,bool clutch=false) {
        pressed_keys[w]=gas;pressed_keys[VK_LMENU]=alt;
        frame_start(0,nullptr,nullptr);
        brake_sample=speed_valid=true;brake=stop?1:0;speed=20;
        unsigned before=hud.messages;
        bool program_change=selected_valid && ::selected!=selected;
        frame_end(0,nullptr,nullptr);
        const bool switching=expected!=Shifter::Unknown;
        assert(hud.messages==before+unsigned(program_change || pressed_keys[VK_F8] || switching));
        if(switching){
            const auto text=expected==Shifter::Manual?"<color value=FFBA50FF>КПП: Механика</color>":
                                                      "<color value=60AAFFFF>КПП: Автомат</color>";
            assert(!strcmp(hud.last,text) && hide_at>GetTickCount64());
            expected=Shifter::Unknown;
        }
        scs_input_event_t event{};
        unsigned count=0;
        while(power_input_event(&event,0,nullptr)==SCS_RESULT_ok){
            assert(++count<=2);
            if(!event.input_index)axis=(int)event.value_float.value;
            else {assert(event.input_index==1);pedal=(int)event.value_float.value;}
            assert(axis!=1 || pedal!=1);
        }
        if(axis!=int(expect) || pedal!=int(clutch))
            fprintf(stderr,"SDK %s: got %d,%d want %d,%d\n",shifter_label,axis,pedal,expect,clutch);
        assert(axis==int(expect) && pedal==int(clutch));
        assert(read_mode(&selected)==(expect?roadtrip::high_power:selected));
        assert(current()==(expect?Power:clutch?Clutch:Idle));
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
        frame(false,false,false);assert(menu==Menu::Closed);
        pressed_keys[VK_CONTROL]=pressed_keys[VK_F8]=false;
    }
    assert(hud.messages==5); // two selected program changes and three F8 previews
    puts("PASS: silent kickdown and release, program changes and settings preview still visible");
    auto configure=[](const char *type){
        scs_named_value_t attrs[2]{};
        attrs[0].name=SCS_TELEMETRY_CONFIG_ATTRIBUTE_shifter_type;
        attrs[0].value.type=SCS_VALUE_TYPE_string;
        attrs[0].value.value_string.value=type;
        scs_telemetry_configuration_t cfg{SCS_TELEMETRY_CONFIG_controls,attrs};
        configuration(SCS_TELEMETRY_EVENT_configuration,&cfg,nullptr);
        assert(current()==Idle);
    };
    // A held Caps key alone cannot tell us whether the game accepted the change.
    pressed_keys[VK_CAPITAL]=true;frame(false,false,false);
    pressed_keys[VK_CAPITAL]=false;frame(false,false,false);
    selected=roadtrip::economy_mode;
    configure("manual");expected=Shifter::Manual;frame(false,false,false);
    configure("manual");frame(false,false,false);
    configure("hshifter");frame(false,false,false);
    configure("arcade");expected=Shifter::Automatic;frame(false,false,false);
    configure("automatic");frame(false,false,false);
    test_adaptive(probes,actor,selected);
    test_hint_events();
    configure("unknown");frame(false,false,false);
    configure("manual");frame(false,false,false);
    puts("PASS: confirmed automatic/manual changes, color, priority over program, no guessed/duplicate notices");
    clutch_key='V';
    for(auto type:{"manual","hshifter"}){
        configure(type);
        frame(false,false,false);
        pressed_keys['V']=true;frame(false,false,false); // no verified vehicle
        pressed_keys['V']=false;frame(false,false,false);
    }
    HBench bench((uintptr_t)actor);
    test_brake_input(page+2600,(uintptr_t)actor);
    vehicle();configure("manual");bench.poll();frame(false,false,false);
    pressed_keys['V']=true;frame(false,false,false);pressed_keys['V']=false;
    configure("hshifter");
    vehicle("dodge.challengr_23");bench.poll();frame(false,false,false);
    pressed_keys['V']=true;frame(false,false,false);pressed_keys['V']=false;
    vehicle("dodge.vipergts_02",.6f);bench.poll();frame(false,false,false);
    pressed_keys['V']=true;frame(false,false,false);pressed_keys['V']=false;
    vehicle("dodge.vipergts_02",.5f,false);bench.poll();frame(false,false,false);
    pressed_keys['V']=true;frame(false,false,false);pressed_keys['V']=false;
    vehicle();
    for(auto type:{"hshifter"}){
        configure(type);bench.poll();
        frame(false,false,false);
        pressed_keys['V']=true;
        frame(false,false,false,false,true);
        frame(true,true,false,false,true); // kickdown key inert in manual
        frame(false,false,false,true,true);
        pressed_keys['V']=false;frame(false,false,false);
        pressed_keys['V']=true;frame(false,false,false,false,true);
        focused=false;frame(false,false,false);
        focused=true;frame(false,false,false);
        pressed_keys['V']=false;frame(false,false,false);
        pressed_keys['V']=true;frame(false,false,false,false,true);
        activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);frame(false,false,false);
        activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);frame(false,false,false);
        pressed_keys['V']=false;frame(false,false,false);
        pressed_keys['V']=true;frame(false,false,false,false,true);
        power_input_activity(0,nullptr);frame(false,false,false);
        power_input_activity(1,nullptr);frame(false,false,false);
        pressed_keys['V']=false;frame(false,false,false);
        pressed_keys['V']=true;frame(false,false,false,false,true);
        configure("automatic");expected=Shifter::Automatic;frame(false,false,false);
        configure(type);expected=Shifter::Manual;frame(false,false,false); // still held
        pressed_keys['V']=false;frame(false,false,false);
    }
    expected=Shifter::Automatic;
    for(auto type:{"automatic","arcade","unknown"}){
        configure(type);frame(false,false,false);
        const bool power=strcmp(type,"unknown")!=0;
        pressed_keys['V']=true;frame(false,false,false);
        frame(true,true,power);
        pressed_keys['V']=false;frame(true,true,power);
        frame(false,false,false);
    }
    // A mode change may happen between two SDK polls.
    configure("hshifter");bench.poll();frame(false,false,false);
    pressed_keys['V']=true;frame(false,false,false,false,true);
    configure("automatic");update_outputs(GetTickCount64());
    pressed_keys[w]=pressed_keys[VK_LMENU]=true;
    update_outputs(GetTickCount64());
    scs_input_event_t out{};
    assert(power_input_event(&out,0,nullptr)==SCS_RESULT_ok && out.input_index==1 && out.value_float.value==0);
    assert(power_input_event(&out,0,nullptr)==SCS_RESULT_ok && out.input_index==0 && out.value_float.value==1);
    assert(power_input_event(&out,0,nullptr)==SCS_RESULT_not_found);
    pressed_keys[w]=pressed_keys[VK_LMENU]=pressed_keys['V']=false;
    // Model A1 -> 1 while the SDK continues reporting automatic, then
    // real changes in shifter.type. The probe must never force an axis.
    kick_key=0;clutch_key=VK_LMENU;
    auto inspect=[&](const char *type,bool alt,int input,int effective,const char *label){
        configure(type);bench.poll();
        pressed_keys[VK_LMENU]=false;
        update_outputs(GetTickCount64());
        pressed_keys[VK_LMENU]=alt;
        update_outputs(GetTickCount64());
        scs_input_event_t event{};
        while(power_input_event(&event,0,nullptr)==SCS_RESULT_ok){}
        frame_start(0,nullptr,nullptr);
        for(int i=2;i<=3;i++){
            int v=i==2?input:effective;
            scs_value_t raw{};raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=v/100.f;
            sample("",0,v<0?nullptr:&raw,(void*)(intptr_t)i);
        }
        check_until=31000;check_next=0;
        auto state=current();
        check_clutch(1000);
        assert(!strcmp(hud.last,label) && current()==state);
        unsigned count=hud.messages;
        check_clutch(1001);check_clutch(31000);
        assert(!check_until && count==hud.messages);
    };
    inspect("automatic",true,0,100,"Авто  Кл 1  Запр 0  SDK 0  Вход 0%  Факт 100%");
    inspect("manual",true,100,0,"Секв  Кл 1  Запр 0  SDK 0  Вход 100%  Факт 0%");
    inspect("manual",true,0,0,"Секв  Кл 1  Запр 0  SDK 0  Вход 0%  Факт 0%");
    inspect("hshifter",true,100,100,"H  Кл 1  Запр 1  SDK 1  Вход 100%  Факт 100%");
    inspect("manual",false,-1,-1,"Секв  Кл 0  Запр 0  SDK 0  Вход ?  Факт ?");
    puts("PASS: separate clutch key, request, SDK event, input, effective and missing values; timeout");
    wchar_t folder[MAX_PATH],name[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,folder) && GetTempFileNameW(folder,L"rts",0,name));
    assert(clutch_report.open(name,"stand"));
    auto wait_for=[&](const char *needle){
        for(int i=0;i<200;i++){
            if(read_input_file(name).find(needle)!=std::string::npos)return;
            Sleep(10);
        }
        assert(false && "report not published while running");
    };
    wait_for("stand");
    assert(read_input_file(name).find("down")==std::string::npos);
    for(int i=0;i<7;i++){
        inspect(i?"automatic":"hshifter",true,0,100,i?
            "Авто  Кл 1  Запр 0  SDK 0  Вход 0%  Факт 100%":
            "H  Кл 1  Запр 1  SDK 1  Вход 0%  Факт 100%");
        update_outputs(GetTickCount64()+500);
    }
    wait_for("hold Авто 1 0 0 0 0 100");
    wait_for("other-mode");
    inspect("hshifter",true,100,0,"H  Кл 1  Запр 1  SDK 1  Вход 100%  Факт 0%");
    scs_value_t raw{};raw.type=SCS_VALUE_TYPE_s32;raw.value_s32.value=2;
    sample("",0,&raw,(void*)4);
    raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=1500;
    sample("",0,&raw,(void*)5);
    raw.value_float.value=2;
    sample("",0,&raw,nullptr);
    raw.value_float.value=1;sample("",0,&raw,(void*)6);
    raw.value_float.value=.62f;sample("",0,&raw,(void*)7);
    raw.value_float.value=.13f;sample("",0,&raw,(void*)1);
    raw.type=SCS_VALUE_TYPE_bool;
    raw.value_bool.value=1;sample("",0,&raw,(void*)8);
    raw.value_bool.value=0;sample("",0,&raw,(void*)9);
    raw.value_bool.value=1;sample("",0,&raw,(void*)10);
    assert(pedals.electric==1);
    auto now=GetTickCount64();
    for(auto offset:{150,500,1000,2000,3000})update_outputs(now+offset);
    wait_for("hold H 1 1 1 1 100 0 2 1500 7.2");
    pressed_keys[VK_LMENU]=false;
    update_outputs(now+3100);
    while(power_input_event(&out,0,nullptr)==SCS_RESULT_ok){}
    frame_start(0,nullptr,nullptr);
    update_outputs(now+3400);
    update_outputs(now+4300);update_outputs(now+6700);
    clutch_report.close();
    auto report=read_input_file(name);
    assert(report.find("released H 1 1 0 0 -1 -1 ?")!=std::string::npos);
    assert(report.find("down H")==report.rfind("down H"));
    size_t count=0;
    for(auto pos=report.find("down ");pos!=std::string::npos;pos=report.find("down ",pos+1))++count;
    assert(report.find("virtual")!=std::string::npos);
    assert(report.find(" 100 62 13 1 0 1 0 0 -1.0 -1.0 -1 -1 -1\n")!=std::string::npos);
    assert(report.find("follow H")!=std::string::npos);
    assert(report.find(" -1 -1 -1 -1 -1 -1 0 0 -1.0 -1.0 -1 -1 -1\n")!=std::string::npos);
    assert(count==6 && DeleteFileW(name));
    puts("PASS: live clutch file, automatic suppression, manual SDK/input/effective mismatch, release, last six attempts");
    kick_key=clutch_key=VK_LMENU;
    configure("hshifter");bench.prepare();
    test_h_adapter(page+3000,bench);
    test_pause_gear(bench);
    test_h_cruise_report(bench);
    test_in_gear_start(bench);
    bench.prepare();
    test_viper_start(bench,w);
    // inspect() consumed SDK events directly, outside the frame recorder.
    axis=delivered[0]/100;pedal=delivered[1]/100;
    configure("automatic");expected=Shifter::Automatic;frame(false,false,false);
    frame(true,true,true);frame(false,false,false);
    configure("manual");expected=Shifter::Manual;frame(false,false,false);frame(true,true,false);
    configure("hshifter");bench.poll();frame(true,true,false);
    frame(false,false,false);frame(true,true,false,false,true);
    vehicle("other");frame(true,true,false);
    frame(false,false,false);brake_game_root=0;h_hook_ready=false;clutch_key=0;
    puts("PASS: clutch press/hold/release, shifter transitions, pause, focus, disconnect, simultaneous inputs and axis order");
    assert(restore());
    for(unsigned i=0;i<3;i++)assert(!memcmp(page+patches[i].rva,variants[i],7));
    assert(thunk_memory.reset());
    base=patch_count=0;adaptive_var=nullptr;original_reader=nullptr;
    power_input_activity(0,nullptr);power_device_registered=false;kick_key=0;
    puts("PASS: W + Alt, double W then Alt, brake, release, pause, expiry, full SDK axis, High Power, 3 cruise comparisons and restoration");
}
static scs_result_t SCSAPIFUNC verify_device(const scs_input_device_t *device){
    assert(device->type==SCS_INPUT_DEVICE_TYPE_semantical && device->input_count==6);
    assert(!strcmp(device->inputs[4].name,"gearuphint") && device->inputs[4].value_type==SCS_VALUE_TYPE_bool);
    assert(!strcmp(device->inputs[5].name,"geardownhint") && device->inputs[5].value_type==SCS_VALUE_TYPE_bool);
    assert(!strcmp(device->inputs[2].name,"ignitionon") && device->inputs[2].value_type==SCS_VALUE_TYPE_bool);
    assert(!strcmp(device->inputs[3].name,"ignitionstrt") && device->inputs[3].value_type==SCS_VALUE_TYPE_bool);
    assert(!strcmp(device->inputs[1].name,"clutch") && device->inputs[1].value_type==SCS_VALUE_TYPE_float);
    assert(!strcmp(device->inputs[0].name,"aforward") && device->inputs[0].value_type==SCS_VALUE_TYPE_float);
    return SCS_RESULT_ok;
}
static scs_result_t SCSAPIFUNC accept_axes_only(const scs_input_device_t *device){
    if(device->input_count==6 || device->input_count==4)return SCS_RESULT_unsupported;
    assert(device->input_count==2);
    return SCS_RESULT_ok;
}
int wmain(int argc,wchar_t **argv) {
    scs_input_init_params_v100_t api{};
    api.common.game_id="ats";api.register_device=accept_axes_only;
    assert(scs_input_init(SCS_INPUT_VERSION_1_00,&api)==SCS_RESULT_ok);
    assert(!ignition_available && !hints_available);
    scs_input_shutdown();
    api.register_device=[](const scs_input_device_t *d)->scs_result_t{
        return d->input_count==4?SCS_RESULT_ok:SCS_RESULT_unsupported;
    };
    assert(scs_input_init(SCS_INPUT_VERSION_1_00,&api)==SCS_RESULT_ok && ignition_available && !hints_available);
    scs_input_shutdown();
    api.register_device=verify_device;
    assert(scs_input_init(SCS_INPUT_VERSION_1_00,&api)==SCS_RESULT_ok);
    assert(ignition_available && hints_available);
    test_owned_memory();test_signature_resolution();test_lever_bindings();test_remapped_lever();test_load();test_cruise();
    scs_input_shutdown();
    assert(argc==1 || argc==2);
    if(argc==2) {
        // Map PE sections as resources: no game code, imports or entrypoint run.
        HMODULE image=LoadLibraryExW(argv[1],nullptr,LOAD_LIBRARY_AS_IMAGE_RESOURCE|LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE);
        assert(image);uintptr_t mapped=(uintptr_t)image&~(uintptr_t)3;
        roadtrip::NativeSites native;
        assert(roadtrip::resolve_native_sites(mapped,native));
        uint32_t gate=0,accessor=0;
        assert(roadtrip::resolve_h_site(mapped,gate,accessor) && gate && accessor);
        assert(!memcmp((void*)(mapped+gate),"\xff\x90\x88\x00\x00\x00",6));
        assert(!memcmp((void*)(mapped+accessor),"\x0f\xb6\x81\xdc\x00\x00\x00\xc3",8));
        uint32_t selector=0,layout_reader=0;
        assert(roadtrip::resolve_h_layout(mapped,gate,selector,layout_reader));
        assert(selector && layout_reader && *(unsigned char*)(mapped+selector)==0xe8);
        assert(!roadtrip::resolve_h_layout(mapped,gate+1,selector,layout_reader));
        assert(roadtrip::resolve_h_layout(mapped,gate,selector,layout_reader));
        printf("PASS: unique H clutch decision %x, native H simulation %x and matching reader %x\n",
               gate,selector,layout_reader);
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
    load_settings();assert(!kick_key && !clutch_key);
    assert(save_key(VK_LMENU));load_settings();assert(kick_key==VK_LMENU);
    assert(save_key(VK_RMENU));load_settings();assert(kick_key==VK_RMENU);
    assert(save_key(0));load_settings();assert(!kick_key);
    auto tap=[](unsigned key){
        pressed_keys[key]=true;
        auto message=capture();
        assert(!capture()); // held key must not repeat
        pressed_keys[key]=false;assert(!capture());
        return message;
    };
    menu=Menu::Home;waiting=true;pressed_keys[VK_LMENU]=true;
    capture();assert(!kick_key && waiting);
    pressed_keys[VK_LMENU]=false;capture();assert(!waiting);
    tap('1');tap(VK_LMENU);assert(kick_key==VK_LMENU && menu==Menu::Closed);
    menu=Menu::Home;tap('1');tap(VK_ESCAPE);
    assert(menu==Menu::Closed && kick_key==VK_LMENU);
    menu=Menu::Home;tap('3');assert(menu==Menu::Clutch);
    tap('S');tap('W');tap('N');tap(VK_LSHIFT);assert(menu==Menu::Clutch && !clutch_key);
    tap(VK_LMENU);load_settings();assert(menu==Menu::Closed && clutch_key==VK_LMENU && kick_key==VK_LMENU);
    menu=Menu::Home;tap('3');
    tap('V');load_settings();assert(clutch_key=='V' && kick_key==VK_LMENU);
    menu=Menu::Home;tap('1');tap('V');load_settings();
    assert(menu==Menu::Closed && kick_key=='V' && clutch_key=='V');
    menu=Menu::Home;tap('1');tap(VK_DELETE);load_settings();assert(!kick_key && clutch_key=='V');
    menu=Menu::Home;tap('1');tap(VK_LMENU);
    menu=Menu::Home;tap('3');tap(VK_ESCAPE);assert(clutch_key=='V');
    menu=Menu::Home;tap('3');tap('B');load_settings();assert(clutch_key=='B');
    menu=Menu::Home;tap('3');tap(VK_DELETE);load_settings();assert(!clutch_key && kick_key==VK_LMENU);
    puts("PASS: clutch assignment, conflicts, cancel, change, clear and persistence");
    assert(brake_tenths==20);
    auto parked_frame=[](bool ctrl,bool f8){
        pressed_keys[VK_CONTROL]=pressed_keys[VK_LCONTROL]=ctrl;
        pressed_keys[VK_F8]=f8;
        frame_start(0,nullptr,nullptr);
        speed_valid=true;speed=0;
        frame_end(0,nullptr,nullptr);
    };
    assert(WritePrivateProfileStringW(L"shortcuts",L"menu_vk",L"118",name)); // F7
    assert(WritePrivateProfileStringW(L"shortcuts",L"toggle_vk",L"0",name));
    assert(WritePrivateProfileStringW(L"shortcuts",L"reload_vk",L"0",name));
    load_settings();
    assert(conflict(VK_F7) && !conflict(VK_F8) && !conflict(VK_F10) && !conflict(VK_F11));
    parked_frame(false,false);parked_frame(true,true);
    assert(menu==Menu::Closed);
    pressed_keys[VK_F7]=true;parked_frame(true,false);assert(menu==Menu::Home);
    pressed_keys[VK_F7]=false;parked_frame(true,false);
    pressed_keys[VK_F7]=true;parked_frame(true,false);assert(menu==Menu::Closed);
    pressed_keys[VK_F7]=false;parked_frame(false,false);
    assert(WritePrivateProfileStringW(L"shortcuts",nullptr,nullptr,name));
    load_settings();
    puts("PASS: configurable menu shortcut, same key closes and disabled bindings are free");
    assert(WritePrivateProfileStringW(L"input",L"launch_ms",L"1500",ini.c_str()));
    load_settings(); // The old release timer must not set the idle target.
    assert(drop_rpm==80);
    for(char section:{'0','1','2','3','5'}){
        parked_frame(false,false);
        parked_frame(true,true);parked_frame(true,true);
        assert(menu==Menu::Home && shown);
        parked_frame(false,false);
        if(section!='0')tap(section);
        if(section=='2'){tap(VK_RIGHT);assert(draft_brake==21);}
        if(section=='5'){tap(VK_LEFT);assert(draft_launch==70);}
        assert(menu==(section=='0'?Menu::Home:section=='1'?Menu::Kickdown:section=='2'?Menu::Brake:
                      section=='5'?Menu::Launch:Menu::Clutch));
        parked_frame(true,false);parked_frame(true,true);parked_frame(true,true);
        assert(menu==Menu::Closed && !shown && enabled && current()==Idle);
        assert(brake_tenths==20 && kick_key==VK_LMENU && !clutch_key);
    }
    parked_frame(false,false);
    assert(drop_rpm==80);
    menu=Menu::Home;waiting=false;tap('5');tap(VK_RIGHT);
    assert(menu==Menu::Launch && settings_text("").find("90")!=std::string::npos);
    tap(VK_RETURN);load_settings();assert(menu==Menu::Closed && drop_rpm==90);
    menu=Menu::Home;tap('5');
    for(int i=0;i<30;++i)tap(VK_RIGHT);
    assert(draft_launch==120);
    for(int i=0;i<30;++i)tap(VK_LEFT);
    assert(draft_launch==40);
    tap(VK_ESCAPE);load_settings();assert(drop_rpm==90);
    menu=Menu::Home;tap('5');tap(VK_BACK);tap(VK_RETURN);
    load_settings();assert(drop_rpm==80 && brake_tenths==20);
    assert(!save_launch(30) && !save_launch(81) && !save_launch(130));
    puts("PASS: idle RPM drop adjustment, step, limits, cancel, save and default");
    // Keep Ctrl held between taps.
    parked_frame(true,true);parked_frame(true,false);parked_frame(true,true);
    assert(menu==Menu::Closed && !shown);
    parked_frame(false,false);
    menu=Menu::Home;waiting=false;tap('4');assert(menu==Menu::Closed && check_until>GetTickCount64());
    menu=Menu::Home;tap('4');assert(menu==Menu::Closed && !check_until);
    puts("PASS: Ctrl+F8 closes every page, discards draft, ignores held F8 and allows held Ctrl");
    menu=Menu::Home;tap('2');
    assert(menu==Menu::Brake && settings_text("").find("2.0")!=std::string::npos);
    tap(VK_LEFT);assert(draft_brake==19 && brake_tenths==20);
    tap(VK_ESCAPE);assert(menu==Menu::Closed && brake_tenths==20 && read_brake(-1)==-1);
    menu=Menu::Home;tap('2');tap(VK_OEM_PLUS);tap(VK_ADD);tap(VK_RIGHT);
    assert(draft_brake==23 && brake_tenths==20);
    tap(VK_RETURN);assert(menu==Menu::Closed && brake_tenths==23);
    brake_tenths=20;load_settings();assert(brake_tenths==23 && kick_key==VK_LMENU);
    brake_actor=42;
    assert(read_brake_intensity(&stock,42)==2.3f && read_brake_intensity(&stock,43)==stock);
    reset_controls();assert(read_brake_intensity(&stock,42)==stock);
    menu=Menu::Home;tap('2');
    for(int i=0;i<50;i++)tap(VK_SUBTRACT);
    assert(draft_brake==10);
    for(int i=0;i<50;i++)tap(VK_RIGHT);
    assert(draft_brake==40);
    tap(VK_BACK);assert(draft_brake==20);
    tap(VK_OEM_MINUS);assert(draft_brake==19);
    leave_drive();assert(menu==Menu::Closed && brake_tenths==23);
    for(int v=10;v<=40;++v){assert(save_brake(v));load_settings();assert(brake_tenths==v);}
    assert(!save_brake(9) && !save_brake(41));
    for(auto invalid:{L"4.1",L"0",L"nan",L"2.13",L"1.0x"}){
        assert(WritePrivateProfileStringW(L"input",L"brake_intensity",invalid,name));
        load_settings();assert(brake_tenths==20);
    }
    menu=Menu::Home;tap('1');tap(VK_DELETE);assert(menu==Menu::Closed && !kick_key);
    ini=std::wstring(name)+L"\\no.ini";
    menu=Menu::Home;tap('2');tap(VK_RIGHT);
    assert(!strcmp(tap(VK_RETURN),"Ошибка записи INI") && menu==Menu::Brake && brake_tenths==20);
    tap(VK_ESCAPE);
    puts("PASS: HUD brake editing, release gate, 31 levels, cancel, reset, owner, invalid input and failed write");
    DeleteFileW(name);
    assert(conflict(VK_F8) && conflict('W') && conflict('S') && !conflict(VK_LMENU));
    puts("PASS: manual/auto transitions, blocked input, double brake + owner, binding changes and legacy INI");
    test_cruise_cost();test_late_profile();test_reinit();
    return 0;
}

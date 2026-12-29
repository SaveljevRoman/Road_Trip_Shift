#pragma once
// Hand-entered values from the T56 definition in the Dodge DLC.
static void vehicle(const char *id="dodge.vipergts_02",float top=.5f,bool complete=true) {
    scs_named_value_t a[13]{};
    auto str=[&](int i,const char *name,const char *value){
        a[i].name=name;a[i].value.type=SCS_VALUE_TYPE_string;a[i].value.value_string.value=value;
    };
    str(0,"id",id);str(1,"brand_id","dodge");
    a[2].name="gears.forward";a[2].value.type=SCS_VALUE_TYPE_u32;a[2].value.value_u32.value=6;
    a[3].name="gears.reverse";a[3].value.type=SCS_VALUE_TYPE_u32;a[3].value.value_u32.value=1;
    float ratios[]={3.07f,-2.9f,2.66f,1.78f,1.3f,1,.74f,top};
    for(int i=0;i<8;i++){
        a[i+4].name=i==0?"differential.ratio":i==1?"reverse.ratio":"forward.ratio";
        a[i+4].index=i<2?0:i-2;
        a[i+4].value.type=SCS_VALUE_TYPE_float;a[i+4].value.value_float.value=ratios[i];
    }
    if(!complete)a[11].name=nullptr;
    scs_telemetry_configuration_t cfg{"truck",a};
    configuration(SCS_TELEMETRY_EVENT_configuration,&cfg,nullptr);
}
static unsigned char stock_auto(void *box){return static_cast<unsigned char*>(box)[0xdc];}

struct HBench {
    uintptr_t table[18]{};
    alignas(8) unsigned char game[0x31b8]{},player[0x20]{},box[0x110]{};
    uintptr_t root=(uintptr_t)game;
    HBench(uintptr_t actor){
        h_accessor=stock_auto;table[17]=(uintptr_t)stock_auto;
        auto tab=(uintptr_t)table,ptr=(uintptr_t)player;
        memcpy(game+0x31b0,&ptr,8);memcpy(player+0x18,&actor,8);
        memcpy(box,&tab,8);memcpy(box+0x10,&actor,8);box[0x78]=2;
        brake_game_root=(uintptr_t)&root;h_hook_ready=true;
    }
    void poll(int stock=0){
        box[0xdc]=1;
        h_decide(box,stock,stock_auto);
    }
    void prepare(){poll();update_outputs(GetTickCount64());}
};

// Call the published Win64 adapter with a test H-shifter. Check both the
// chosen gear in ESI and the normal automatic-clutch result in AL.
static void test_h_adapter(unsigned char *code,HBench &b){
    unsigned char probe[]={
        0x56,0x48,0x83,0xec,0x20,0x8b,0xf2,0x48,0x8b,0x01,
        0xe8,0,0,0,0,0x0f,0xb6,0xc0,0xc1,0xe6,8,0x0b,0xc6,
        0x48,0x83,0xc4,0x20,0x5e,0xc3
    };
    auto target=h_stub();assert(target);
    int32_t rel=int32_t(target-(code+15));memcpy(probe+11,&rel,4);
    memcpy(code,probe,sizeof probe);
    using Fn=int(*)(void*,int);
    auto run=(Fn)code;
    auto tick=[&](int stock=0){
        b.box[0xdc]=1;
        return run(b.box,stock);
    };
    // Call the layout reader through the same Win64 adapter as ATS.
    h_layout_reader=[](void *v){return *static_cast<int*>(v);};
    auto frame=code+96;
    unsigned char test_layout[]={0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xfa,
        0xe8,0,0,0,0,0x48,0x83,0xc4,0x20,0x5f,0xc3};
    auto stub=h_layout_stub();assert(stub);
    rel=int32_t(stub-(frame+13));memcpy(test_layout+9,&rel,4);
    memcpy(frame,test_layout,sizeof test_layout);
    int profile=1;
    auto read=(int(*)(void*,void*))frame;
    auto layout=[&]{return read(&profile,b.box);};
    assert(tick()==1 && layout()==1);
    auto now=GetTickCount64();
    auto keys=[&](bool alt,bool up,bool lower,bool n=false){
        pressed_keys[VK_LMENU]=alt;pressed_keys[VK_LSHIFT]=up;pressed_keys[VK_LCONTROL]=lower;
        pressed_keys['N']=n;update_outputs(now);
    };
    speed_valid=true;speed=0;engine_gear=0;engine_rpm=867;
    // Exercise the real adapter with remapped keys, then restore the profile.
    const std::string drive="mix dforward `keyboard.w?0`\nmix dbackward `keyboard.s?0`\n";
    apply_bindings(profile_bindings(drive+"mix gearup `keyboard.u?0`\nmix geardown `keyboard.j?0`\nmix gear0 `keyboard.m?0`\n"));
    b.poll();keys(false,false,false);
    keys(true,true,false);assert(tick()==0);
    keys(true,false,false);
    auto tap=[&](unsigned key,int gear){
        pressed_keys[key]=true;update_outputs(now);assert(tick()==gear*256);
        assert(rts_visual::read(now)==gear);
        engine_gear=gear;pressed_keys[key]=false;update_outputs(now);
        assert(rts_visual::read(now)==rts_visual::off);
    };
    tap('U',1);tap('U',2);tap('J',1);tap('M',0);
    puts("PASS: H preview from the live lever path, cleared on confirmation");
    keys(false,false,false);
    apply_bindings(profile_bindings(drive+gear_profile));
    b.poll();keys(false,false,false);
    keys(false,true,false);assert(tick()==1);
    wchar_t logdir[MAX_PATH],report[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,logdir) && GetTempFileNameW(logdir,L"rts",0,report));
    assert(clutch_report.open(report,"stand"));
    // Bare Shift must offer the next gear on key up, with no SDK pedal.
    keys(false,false,false);
    assert(tick()==256 && current()==Idle && layout()==2);
    assert(profile==1 && read(&profile,b.player)==1);
    assert(tick(3)==769 && layout()==1);
    assert(tick()==256 && layout()==2);
    h_until=0;assert(layout()==1 && tick()==1);
    keys(false,false,false);assert(tick()==256 && layout()==2);
    engine_gear=1;
    keys(false,false,false);assert(tick()==256 && current()==Idle && layout()==1);
    speed=9;
    keys(false,true,false);keys(false,false,false);
    assert(tick()==0 && current()==Idle && layout()==2); // unload into neutral before the next gate
    keys(false,false,false);assert(tick()==0); // drivetrain still in the old gear
    engine_gear=0;
    now+=120;keys(false,false,false);assert(tick()==512 && current()==Idle);
    now+=400;keys(false,false,false);
    assert(tick()==0 && current()==Idle && layout()==2); // clear the native mismatch on N
    keys(false,false,false);
    assert(tick()==0 && current()==Idle && layout()==1); // no latched shift
    clutch_report.close();
    auto data=read_input_file(report);
    for(auto marker:{"attempt H","accepted H","miss H","unload","matching"})
        assert(data.find(marker)!=std::string::npos);
    assert(DeleteFileW(report));
    keys(true,false,false);assert(tick()==0 && current()==Clutch);
    keys(true,true,false);assert(tick()==512); // explicit retry from the last engaged gear
    engine_gear=2;
    keys(true,false,false);keys(false,false,false);now+=900;keys(false,false,false);
    assert(tick()==512 && current()==Idle);
    for(auto shortcut:{VK_F8,VK_F10,VK_F11}){
        keys(false,false,true);
        pressed_keys[shortcut]=true;keys(false,false,true);
        pressed_keys[shortcut]=false;keys(false,false,false);
        assert(tick()==512 && current()==Idle);
    }
    keys(false,true,true);keys(false,true,false);keys(false,false,false);
    assert(tick()==512); // no chord
    keys(false,true,false);now+=800;keys(false,false,false);assert(tick()==512); // no long press
    keys(false,false,true);keys(false,false,false);assert(tick()==0);
    now+=520;keys(false,false,false);assert(tick()==512); // rejected neutral under load
    keys(false,false,false,true);assert(tick()==0 && current()==Idle);
    engine_gear=0;
    keys(false,false,false);keys(false,false,true);keys(false,false,false);
    assert(tick()==0 && current()==Idle); // no reverse while moving
    speed=0;
    keys(false,false,true);keys(false,false,false);
    assert(tick()==-256 && current()==Idle);
    keys(true,false,false);assert(tick()==0); // Alt cancels unconfirmed R
    keys(false,false,false);reset_controls();assert(tick()==1);
    keys(false,false,false);
    puts("PASS: floating, neutral gate, retry after miss, timeout, under load, chords, long press and reverse");
    keys(true,true,false);
    assert(tick()==256 && b.box[0xdc]==0 && current()==Clutch && layout()==1);
    h_until=0;assert(tick()==1 && b.box[0xdc]==1);
    keys(true,true,false);assert(tick()==256);
    keys(false,false,false);assert(tick()==256 && current()==Clutch); // release begins fully depressed
    keys(false,true,false);assert(tick()==256);
    keys(true,false,false);keys(true,true,false);assert(tick()==512);
    keys(true,false,false);keys(true,false,true);assert(tick()==256);
    keys(true,false,false);keys(true,false,false,true);assert(tick()==0);
    speed=4;keys(true,false,false);keys(true,false,true);assert(tick()==0);
    speed=0;keys(true,false,false);keys(true,false,true);assert(tick()==-256);
    keys(true,false,false);keys(true,true,false);assert(tick()==0);
    keys(true,false,false);keys(true,true,true);assert(tick()==0);
    keys(true,false,false);keys(true,true,false);assert(tick()==256);
    b.box[0xdc]=0;assert(run(b.box,0)==0); // physical pedal
    assert(tick(3)==769); // physical lever
    b.box[0xe8]=1;assert(tick()==1);b.box[0xe8]=0;
    b.box[0x78]=1;assert(tick()==1);b.box[0x78]=2;
    b.box[0x10]^=8;assert(tick()==1);b.box[0x10]^=8;
    keys(false,false,false);reset_controls();assert(tick()==1);
    keys(false,false,false);keys(true,true,false);assert(tick()==256);
    for(int i=2;i<=7;i++){
        keys(true,false,false);keys(true,true,false);assert(tick()==(i<7?i:6)*256);
    }
    keys(false,false,false);reset_controls();assert(tick()==1);
    clutch_key=VK_LSHIFT;keys(false,false,false);keys(false,true,false);
    assert(current()==Idle && tick()==1);
    clutch_key=VK_LMENU;keys(false,false,false);reset_controls();
    puts("PASS: H-only gear and clutch adapter, neutral/reverse, native controls, player guard and reset");
}


// A paused simulation sends empty frames. The H handler may run before
// the first telemetry sample, and the input device may reactivate first.
static void test_pause_gear(HBench &b){
    const auto pause=[](){activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);};
    const auto start=[](){activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);};
    auto offer=[&](int native=0){
        b.box[0xdc]=1;
        return int32_t(h_decide(b.box,native,stock_auto)>>32);
    };
    auto frame=[&](int gear){
        frame_start(0,nullptr,nullptr);
        if(gear!=INT_MIN){
            engine_gear=gear;speed_valid=true;speed=gear<0?-2.f:23.f;engine_rpm=1750;
            brake_sample=true;brake=0;clutch_input=clutch_effective=0;
            pedals.running=1;pedals.throttle=0;
        }
        frame_end(0,nullptr,nullptr);
    };
    auto drive=[&](int gear){
        reset_controls();
        b.poll();
        lever.engaged=true;lever.gear=gear;
        frame(gear);assert(offer()==gear);
        frame(gear);assert(offer()==gear && h_applied && current()==Idle);
    };
    auto idle_inputs=[](unsigned flags){
        scs_input_event_t out{};
        while(power_input_event(&out,flags,nullptr)==SCS_RESULT_ok){
            flags=0;
            assert(out.input_index<2 && out.value_float.value==0);
        }
        assert(current()==Idle && !clutch_target && !start_target && !brake_actor && !cruise.hint);
    };
    for(int gear:{1,2,3,4,5,6,-1}){
        drive(gear);
        pause();
        frame(INT_MIN);frame(INT_MIN);
        assert(!h_owner && !h_until && !h_trying && offer()==gear && !h_applied);
        idle_inputs(0);
        start();
        assert(offer()==gear); // first native poll precedes frame_end
        frame(gear);assert(offer()==gear && !lever.trying);
        idle_inputs(0);
    }
    drive(5);
    pressed_keys[VK_LSHIFT]=true;frame(5);assert(lever.tap);
    power_input_activity(0,nullptr);
    pause();frame(INT_MIN);start();
    assert(offer()==5 && !h_applied);
    idle_inputs(SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame|SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation);
    assert(offer()==5);
    apply_bindings({});frame(0);assert(offer()==5);
    apply_bindings(profile_bindings("mix dforward `keyboard.w?0`\nmix dbackward `keyboard.s?0`\n"+std::string(gear_profile)));
    frame(5);
    pressed_keys[VK_LSHIFT]=false;frame(5);
    assert(offer()==5 && !lever.tap && !lever.trying);
    pause();power_input_activity(0,nullptr);power_input_activity(1,nullptr);
    frame(INT_MIN);assert(offer()==5 && !h_applied);start();assert(offer()==5);
    frame(5);assert(offer()==5);
    // The first input poll after a device notification can follow telemetry.
    idle_inputs(SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame|SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation);
    assert(offer()==5);
    pause();start();frame(INT_MIN);assert(offer()==5);
    frame(5);assert(offer()==5);
    puts("PASS: confirmed H gears survive pause, empty frames, both activation orders and a delayed profile read");

    // Menu transitions are not the same as a suspended simulation: native
    // input may poll before "started", even with the SDK device offline.
    // Once the regular H layout sees N it may require a new clutch stroke.
    auto configure_mode=[](const char *name){
        scs_named_value_t attrs[2]{};
        attrs[0].name=SCS_TELEMETRY_CONFIG_ATTRIBUTE_shifter_type;
        attrs[0].value.type=SCS_VALUE_TYPE_string;
        attrs[0].value.value_string.value=name;
        scs_telemetry_configuration_t cfg{SCS_TELEMETRY_CONFIG_controls,attrs};
        configuration(SCS_TELEMETRY_EVENT_configuration,&cfg,nullptr);
    };
    for(int gear:{1,2,3,4,5,6,-1}){
        drive(gear);
        // Input can stop in the middle of a frame, after samples were cleared.
        frame_start(0,nullptr,nullptr);
        power_input_activity(0,nullptr);
        frame_end(0,nullptr,nullptr);
        pause();
        frame(INT_MIN);
        assert(offer()==gear);
        assert(!h_applied && !h_owner && !h_trying && b.box[0xdc]==1);
        idle_inputs(0);
        configure_mode("hshifter");
        vehicle(); // repeated config, same player and same physical box
        assert(offer()==gear);
        scs_telemetry_frame_start_t first{};
        first.flags=SCS_TELEMETRY_FRAME_START_FLAG_timer_restart;
        frame_start(0,&first,nullptr);frame_end(0,nullptr,nullptr);
        assert(offer()==gear);
        start();
        assert(offer()==gear); // the device itself is still off
        power_input_activity(1,nullptr);
        assert(offer()==gear);
        frame(gear);assert(offer()==gear && h_applied && !lever.trying);
        idle_inputs(0);
    }
    drive(4);pause();start();
    scs_telemetry_frame_start_t restart{};
    restart.flags=SCS_TELEMETRY_FRAME_START_FLAG_timer_restart;
    frame_start(0,&restart,nullptr);
    assert(offer()==4);
    frame(4);assert(offer()==4);
    // SDK may publish configuration BEFORE the pause notification. Also
    // cover one last ordinary telemetry frame after input deactivation.
    drive(6);configure_mode("hshifter");vehicle();pause();assert(offer()==6);
    start();frame(6);assert(offer()==6);
    drive(4);power_input_activity(0,nullptr);frame(4);pause();
    assert(offer()==4);start();power_input_activity(1,nullptr);assert(offer()==4);
    drive(3);frame(INT_MIN);pause();assert(offer()==3);start();frame(3);assert(offer()==3);
    drive(4);pause();power_input_activity(0,nullptr);start();
    frame_start(0,nullptr,nullptr);frame_end(0,nullptr,nullptr);
    power_input_activity(1,nullptr);frame(4);assert(offer()==4);
    drive(3);pause();configure_mode("automatic");start();assert(!offer());
    configure_mode("hshifter");
    puts("PASS: H menu handles repeated controls ahead of pause, delayed deactivation and missing SDK sample");
    drive(4);pause();configure_mode("manual");start();assert(!offer());
    configure_mode("hshifter");
    drive(4);pause();vehicle();
    // An identical T56 definition is not permission to move another lever.
    alignas(8) unsigned char replacement[sizeof b.box]{};
    memcpy(replacement,b.box,sizeof replacement);replacement[0xdc]=1;
    assert(h_decide(replacement,0,stock_auto)==1);
    start();assert(!offer());
    // If telemetry is first it cannot validate an unseen replacement box.
    drive(5);pause();start();frame(5);
    replacement[0xdc]=1;assert(h_decide(replacement,0,stock_auto)==1);
    frame(5);assert(!offer());
    drive(4);pause();b.box[0xe8]=1;assert(!offer());b.box[0xe8]=0;
    start();assert(!offer());
    drive(4);pause();b.box[0xdc]=0;assert(h_decide(b.box,0,stock_auto)==0);
    start();assert(!offer());
    puts("PASS: game menu retains the confirmed H slot before first SDK frame, timers and identical config, with no pedal or hardware takeover");

    drive(3);power_input_activity(0,nullptr);power_input_activity(1,nullptr);
    pause();start();assert(!offer()); // an earlier disconnect is not a pause
    drive(3);pause();saved_lever.until=0;start();assert(offer()==3); // long pause is fine
    saved_lever.until=0;frame(0);assert(!offer()); // stale after resume
    drive(3);pause();vehicle("other");start();assert(!offer());
    vehicle();drive(4);pause();vehicle();start();assert(offer()==4);
    drive(4);pause();b.box[0x10]^=8;b.poll();start();assert(!offer());b.box[0x10]^=8;
    drive(3);pause();b.poll(2);start();assert(offer(2)==2 && !offer());
    drive(3);pause();focused=false;frame(INT_MIN);focused=true;start();assert(!offer());
    drive(3);pause();start();frame(2);assert(!offer());
    drive(3);pause();start();frame(3);offer();
    pressed_keys['N']=true;frame(3);pressed_keys['N']=false;assert(!offer());
    pause();start();assert(!offer());
    drive(3);lever.trying=true;lever.gear=4;pause();start();assert(!offer());
    drive(3);pressed_keys[VK_LMENU]=true;frame(3);assert(current()==Clutch);
    pause();idle_inputs(0);start();frame(0);idle_inputs(0);
    assert(!offer());pressed_keys[VK_LMENU]=false;
    reset_controls();b.prepare();
    puts("PASS: pause does not replay a pedal, an unconfirmed shift or a gear on a different box");
}

static void test_h_cruise_report(HBench &b){
    wchar_t folder[MAX_PATH],name[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,folder) && GetTempFileNameW(folder,L"rts",0,name));
    assert(clutch_report.open(name,"stand"));
    auto now=GetTickCount64();
    auto tick=[&](int t,bool pressed,int actual,float target,int effective,float braking=0){
        frame_start(0,nullptr,nullptr);
        pressed_keys[VK_LMENU]=pressed;
        engine_gear=actual;engine_rpm=1570;speed_valid=brake_sample=true;
        speed=23;pedals.running=1;pedals.throttle=0;pedals.effective=target>0?30:0;
        brake=0;pedals.brake=0;clutch_input=clutch_effective=effective;
        scs_value_t raw{};raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=target;
        sample("",0,target<0?nullptr:&raw,(void*)12);
        raw.value_float.value=braking;sample("",0,&raw,(void*)13);
        raw.type=SCS_VALUE_TYPE_bool;raw.value_bool.value=false;sample("",0,&raw,(void*)14);
        raw.type=SCS_VALUE_TYPE_u32;raw.value_u32.value=0;sample("",0,&raw,(void*)15);
        b.poll();update_outputs(now+t);
        assert(!cruise.active && !cruise.hint && (current()==Clutch || current()==Idle));
        scs_input_event_t out{};
        while(power_input_event(&out,0,nullptr)==SCS_RESULT_ok)
            assert(out.input_index==1 || (!out.input_index && out.value_float.value==0));
    };
    reset_controls();
    tick(0,false,5,25,0);
    tick(16,true,5,25,0);
    tick(32,true,5,0,85);
    tick(48,false,5,0,100);
    tick(64,false,5,25,0);
    tick(80,true,5,25,0);
    tick(96,true,0,25,0);
    tick(112,true,0,0,0,.25f);
    tick(128,false,5,25,0);
    reset_controls();
    tick(144,false,5,-1,0);
    tick(160,true,5,0,100);
    tick(176,false,5,0,0);
    tick(192,false,5,25,0);
    tick(208,true,5,0,100); // SDK may already have seen the pedal on 'down'
    tick(224,false,5,0,0);
    clutch_report.close();
    auto report=read_input_file(name);
    assert(DeleteFileW(name));
    assert(report.find("cc_prev_kmh cc_kmh effective_brake_pct motor_brake retarder")!=std::string::npos);
    assert(report.find("16 cc-off H")!=std::string::npos && report.find("48 cc-on H")!=std::string::npos);
    assert(report.find("16 neutral H")!=std::string::npos);
    assert(report.find("90.0 0.0 25 0 0\n")!=std::string::npos);
    assert(report.find("-1.0 0.0 0 0 0\n")!=std::string::npos);
    assert(report.find("90.0 0.0 0 0 0\n",report.rfind("0 down H"))!=std::string::npos);
    reset_controls();
    puts("PASS: H report distinguishes CC loss, reactivation, transient neutral, braking and missing data");
}

// R is an example of a profile using short press for electricity and
// long press for the starter. Never infer this key for unknown profiles.
static void test_in_gear_start(HBench &bench){
    wchar_t logdir[MAX_PATH],report[MAX_PATH];
    assert(GetTempPathW(MAX_PATH,logdir) && GetTempFileNameW(logdir,L"rts",0,report));
    assert(clutch_report.open(report,"stand"));
    std::string profile=
        "mix engine `long_press(keyboard.r?0) | semantical.engine?0`\n"
        "mix engineelect `short_press(keyboard.r?0) | semantical.engineelect?0`\n"
        "mix ignitionon `semantical.ignitionon?0`\n"
        "mix ignitionstrt `semantical.ignitionstrt?0`\n";
    start_binding=roadtrip::parse_start_binding(profile);
    assert(start_binding.valid && start_binding.scans.size()==1 && start_binding.scans[0]==0x13);
    assert(!roadtrip::parse_start_binding("").valid);
    assert(!roadtrip::parse_start_binding(profile+profile).valid);
    for(auto marker:{"short_press","long_press","ignitionstrt?0","ignitionon?0","keyboard.r"}){
        auto bad=profile;bad[bad.find(marker)]='X';
        assert(!roadtrip::parse_start_binding(bad).valid);
    }
    const auto key=MapVirtualKeyExW(0x13,MAPVK_VSC_TO_VK_EX,GetKeyboardLayout(0));
    assert(key && key<256);
    int gear=1;
    auto now=GetTickCount64();
    auto tick=[&](unsigned dt,bool alt,bool r,int expected=0){
        pressed_keys[VK_LMENU]=alt;pressed_keys[key]=r;
        bench.poll();update_outputs(now+dt);
        scs_input_event_t out{};
        int seen=0;
        while(power_input_event(&out,0,nullptr)==SCS_RESULT_ok){
            if(out.input_index>=2 && out.value_bool.value){
                assert(!seen);seen=out.input_index;
            }
        }
        assert(seen==expected && delivered[0]==0);
        if(expected)assert(delivered[1]==100 && h_gear==gear && engine_gear==gear);
    };
    auto prepare=[&](int electric){
        now+=3000;
        power_input_activity(1,nullptr);
        speed_valid=true;speed=0;engine_gear=gear;engine_rpm=0;
        pedals.running=0;pedals.electric=electric;
        clutch_input=clutch_effective=100;
        tick(0,false,false);tick(10,true,false);tick(200,true,true);
    };
    for(int g:{1,2,3,4,5,6,-1}){
        gear=g;
        prepare(0);
        tick(420,true,true);tick(760,true,true,2);
        pedals.electric=1;
        tick(800,true,true);tick(1000,true,true,3);
        tick(1100,true,true);tick(1800,true,true);tick(2200,true,true);
        assert(!delivered[2] && !delivered[3]);
        prepare(1);
        tick(1000,true,true,3);
        tick(1100,false,true);assert(!delivered[3]);
        prepare(1);engine_rpm=900;tick(530,true,true); // stock start wins
        engine_rpm=0;tick(1000,true,true);
    }
    clutch_report.close();
    auto data=read_input_file(report);
    assert(data.find("power-on H")!=std::string::npos && data.find("starter H")!=std::string::npos);
    assert(DeleteFileW(report));
    // In .22 both requests were visible at frame end, but neither made it
    // through SDK polling. Reproduce several telemetry ticks between polls.
    assert(GetTempFileNameW(logdir,L"rts",0,report));
    assert(launch_report.open(report,"stand"));
    gear=1;
    prepare(1);
    update_outputs(now+960);
    assert(start_target==3 && !delivered[3]);
    update_outputs(now+980);
    tick(1020,true,true,3);
    tick(1040,true,true);
    tick(1060,true,true);
    tick(1400,true,true);
    assert(!delivered[3]);
    launch_report.close();
    data=read_input_file(report);
    auto requested=data.find("\trequested\t3\t0\n");
    auto confirmed=data.find("\trequested\t3\t3\n");
    auto cleared=data.find("\tcomplete\t0\t0\n");
    assert(data.find("\twaiting\t0\t0\n")<requested);
    assert(requested<confirmed && confirmed<cleared && cleared!=std::string::npos);
    assert(data.find("\tcomplete\t0\t3\n")<cleared);
    assert(DeleteFileW(report));
    prepare(1);
    update_outputs(now+960);
    tick(995,false,true);assert(!delivered[3]);
    prepare(1);
    update_outputs(now+960);
    engine_rpm=1057;tick(1000,true,true);assert(!delivered[3]);
    prepare(1);
    update_outputs(now+960);
    tick(1360,true,true);assert(!delivered[3]);
    prepare(0);
    update_outputs(now+760);
    tick(820,true,true,2);
    pedals.electric=1;
    update_outputs(now+970);
    tick(1040,true,true,3);
    tick(1100,true,false);
    puts("PASS: delayed ignition polls, stock start, timeout and Alt/R cancellation");
    gear=1;
    prepare(1);
    tick(210,true,false);
    clutch_effective=0;
    tick(220,true,true);
    clutch_effective=100;
    tick(330,true,true);
    tick(1000,true,true,3); // pedal telemetry catches up after Alt and R
    for(int i=0;i<11;++i){
        prepare(1);
        switch(i){
            case 0:clutch_input=-1;break;
            case 1:clutch_effective=99;break;
            case 2:speed=.1f;break;
            case 3:speed_valid=false;break;
            case 4:pedals.running=1;break;
            case 5:engine_rpm=-1;break;
            case 6:pedals.electric=-1;break;
            case 7:engine_gear=0;break;
            case 8:tick(400,true,false);break; // short R
            case 9:tick(600,false,true);break; // cancel on Alt release
            case 10:reset_controls();break;
        }
        tick(1000,true,true);
    }
    gear=0;prepare(1);tick(1000,true,true);
    gear=1;prepare(1);vehicle("some.truck");tick(1000,true,true);
    tick(1400,false,false);
    vehicle();start_binding={};pedals={};clutch_input=clutch_effective=-1;
    puts("PASS: verified ignition binding, native start wins, in-gear SDK pulses, cancellation, invalid and missing inputs");
}

// Reproduce the two starts in clutch-check.txt. The engine is running at
// release, W is held, and the previous build dropped the SDK pedal to zero.
static void test_viper_start(HBench &bench,unsigned w){
    scs_input_event_t out{};
    float pedal=-1,gas_axis=-1;
    auto now=GetTickCount64();
    auto poll=[&]{
        int events=0;
        while(power_input_event(&out,0,nullptr)==SCS_RESULT_ok){
            assert(++events<=2);
            (out.input_index?pedal:gas_axis)=out.value_float.value;
        }
        assert(gas_axis==0 && pedal>=0 && pedal<=1);
    };
    auto setup=[&](int gear,float rpm,float speed_mps,bool with_gas=true){
        power_input_activity(1,nullptr);
        pressed_keys[VK_LMENU]=false;pressed_keys[w]=with_gas;
        engine_gear=gear;engine_rpm=rpm;speed_valid=true;speed=speed_mps;
        bench.poll();update_outputs(now);poll();
        assert(pedal==0);
        pressed_keys[VK_LMENU]=true;
        update_outputs(now+10);poll();assert(pedal==1);
        update_outputs(now+42);poll();assert(pedal==1);
        pressed_keys[VK_LMENU]=false;
        update_outputs(now+300);poll();
        now+=300;
    };
    // Replay the fifth-gear release at the polling times in the .22 log.
    // The old curve still requested 56% at +406 ms. Check throttle re-entry
    // separately: no power override, pedal reset or extra wait when W returns.
    for(bool reapply:{false,true}){
        setup(5,4185,242.8f/3.6f,false);
        assert(pedal==1);
        pressed_keys[w]=reapply;
        update_outputs(now+109);poll();assert(pedal>=.32f && pedal<=.36f);
        update_outputs(now+188);poll();assert(pedal==0 && current()==Idle);
        update_outputs(now+313);poll();assert(pedal==0);
        update_outputs(now+406);poll();assert(pedal==0);
        now+=406;
    }
    for(int gear:{1,2,3,4,5,6})for(bool gas:{false,true})for(int dt:{8,16,33,50}){
        setup(gear,2200,18.f,gas);
        assert(pedal==1);
        float previous=pedal;
        int ms=0;
        while(pedal>0 && ms<1000){
            ms+=dt;
            update_outputs(now+ms);poll();
            assert(pedal<=previous && previous-pedal<=.0084f*dt+.011f);
            if(ms>=90 && ms<=100)assert(pedal>=.4f && pedal<=.51f);
            if(ms>=150)assert(pedal<=.08f);
            previous=pedal;
        }
        assert(ms>=172 && ms<=180+dt && pedal==0 && current()==Idle);
        now+=ms;
    }
    // A confirmed rolling shift stays fast even when the car slows down.
    // A low-speed start on first and reverse keep their own curves.
    setup(2,2400,4.f);
    speed=0;update_outputs(now+90);poll();assert(pedal==.5f);
    update_outputs(now+180);poll();assert(pedal==0);now+=200;
    for(int gear:{-1,2})for(bool gas:{false,true})for(int dt:{8,16,33,50}){
        setup(gear,2200,gear==-1?6.f:0.f,gas);
        assert(pedal==1);
        float previous=pedal;
        int ms=0;
        while(pedal>0 && ms<1000){
            ms+=dt;
            update_outputs(now+ms);poll();
            assert(pedal<=previous && previous-pedal<=.0024f*dt+.011f);
            if(ms>=300 && ms<350)assert(pedal>.4f && pedal<.9f);
            previous=pedal;
        }
        assert(ms>=600 && ms<=900 && pedal==0 && current()==Idle);
        now+=ms;
    }
    puts("PASS: rolling 180 ms shift on gears 1-6, W re-entry, fifth-gear timings, standstill and reverse unchanged");

    // Samples from .24 trials 9 and 19. Replay recorded RPM and speed
    // as inputs only. The stand has no ATS engine or drivetrain simulation.
    struct LaunchSample {int ms;float rpm,kmh;int min_axis,max_axis;};
    auto replay=[&](const LaunchSample *points,size_t count){
        setup(1,points[0].rpm,points[0].kmh/3.6f);
        for(size_t j=1;j<count;j++){
            const auto &p=points[j];
            engine_rpm=p.rpm;speed=p.kmh/3.6f;
            update_outputs(now+p.ms);poll();
            assert(delivered[1]>=p.min_axis && delivered[1]<=p.max_axis);
        }
        // Lifting off must not instantly dump the pedal. Pressing Alt
        // during the return has priority over all recovery logic.
        const auto end=now+points[count-1].ms;
        const float was=pedal;
        pressed_keys[w]=false;update_outputs(end+16);poll();
        assert(std::fabs(pedal-was)<=.04f);
        pressed_keys[VK_LMENU]=true;update_outputs(end+32);poll();assert(pedal==1);
        now=end+50;
    };
    const LaunchSample flat[]={
        {0,1311,.005f,100,100},{47,1433,.005f,79,84},{94,1580,.005f,60,65},
        {172,1794,.005f,53,59},{235,1954,.005f,46,52},{313,1903,.079f,39,45},
        {375,1711,.464f,34,40},{453,1468,1.029f,37,42},{516,1125,1.839f,41,46},
        {594,737,2.9f,47,51}
    };
    const LaunchSample slow[]={
        {0,3055,5.898f,100,100},{62,3368,5.906f,78,83},{140,3686,5.915f,59,64},
        {203,3951,5.922f,51,57},{265,3995,5.862f,44,50},{344,3940,5.603f,37,43},
        {406,3821,5.107f,30,36},{484,3649,4.371f,23,29},{547,3387,3.386f,22,27},
        {609,3040,2.127f,26,32},{687,2585,.58f,31,36},{750,2002,.11f,35,41},
        {812,1377,.876f,42,46},{890,681,2.489f,47,52}
    };
    replay(flat,sizeof(flat)/sizeof(*flat));
    replay(slow,sizeof(slow)/sizeof(*slow));
    puts("PASS: .24 first-gear traces, anticipatory recovery under load, throttle lift and immediate re-press");

    // SDK polls before frame_end. Braking and a low RPM alone never press
    // the clutch. A new physical press can take effect in that same poll.
    setup(1,1400,7,false);
    update_outputs(now+200);poll();assert(pedal==0);
    bench.poll();assert(h_applied);
    engine_rpm=563;speed=9.034f/3.6f;pedals.running=1;
    brake_sample=true;brake=.13f;pedals.brake=13;
    update_outputs(now+216);poll();assert(pedal==0);
    auto first_poll=[&]{return power_input_event(&out,SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame,nullptr);};
    assert(first_poll()==SCS_RESULT_not_found && delivered[1]==0);
    pressed_keys[VK_LMENU]=true;
    focused=false;assert(first_poll()==SCS_RESULT_not_found);focused=true;
    const auto expires=h_until.load();h_until=0;
    assert(first_poll()==SCS_RESULT_not_found);h_until=expires;
    bench.poll(1);assert(first_poll()==SCS_RESULT_not_found);bench.poll();
    assert(first_poll()==SCS_RESULT_ok && out.input_index==1 && out.value_float.value==1.f);
    assert(power_input_event(&out,0,nullptr)==SCS_RESULT_not_found);
    assert(current()==Clutch && delivered[0]==0 && lever.gear==1 && start_target==0);
    update_outputs(now+232);poll();assert(delivered[1]==100);
    pressed_keys[VK_LMENU]=false;
    brake=0;pedals={};now+=300;
    puts("PASS: clutch re-press at input poll, no auto-clutch on braking, focus, timeout and lever guards");

    // The driver, not the plugin, supplies extra gas on a hill. A slow
    // rollback cannot close the pedal. Match RPM before handing back to ATS.
    pedals.throttle=0;
    setup(1,867,0,false);
    for(int ms=20;ms<=700;ms+=20){
        speed=-ms*.001f;engine_rpm=800;
        update_outputs(now+ms);poll();
        assert(pedal>.4f && gas_axis==0);
    }
    const float idle_pedal=pedal;
    pressed_keys[w]=true;pedals.throttle=50;engine_rpm=1600;
    for(int ms=720;ms<=1100;ms+=20){update_outputs(now+ms);poll();}
    assert(pedal<idle_pedal && pedal>.25f && gas_axis==0);
    speed=4.5f;engine_rpm=1100;
    for(int ms=1120;ms<=1500;ms+=20){update_outputs(now+ms);poll();}
    assert(pedal==0 && gas_axis==0 && current()==Idle);
    now+=1600;pedals={};
    puts("PASS: rollback, driver throttle, no injected gas, clutch release on forward motion");

    // Persist launch frames independently from ordinary shifts. Logging
    // must not change the axis and must survive the next six road shifts.
    {
        wchar_t dir[MAX_PATH],name[MAX_PATH];
        assert(GetTempPathW(MAX_PATH,dir) && GetTempFileNameW(dir,L"rts",0,name));
        assert(launch_report.open(name,"stand"));
        scs_telemetry_frame_start_t frame{};frame.paused_simulation_time=1234567;
        frame_start(0,&frame,nullptr);
        scs_value_t raw{};raw.type=SCS_VALUE_TYPE_fvector;raw.value_fvector.z=-2.5f;
        sample("",0,&raw,(void*)11);
        setup(1,2100,0);
        for(int ms=16;ms<=2608;ms+=16){
            speed=ms/200.f;
            update_outputs(now+ms);poll();
            if(ms==400)assert(pedal>=.29f && pedal<=.33f);
        }
        now+=2700;
        for(int i=0;i<8;++i){setup(3,3500,20);now+=240;}
        assert(launch_report.attempts.size()==1);
        for(int i=0;i<7;++i){setup(1,1700,0);now+=310;}
        assert(launch_report.attempts.size()==6);
        setup(1,1750,0);
        for(int ms=16;ms<=2608;ms+=16){speed=ms/200.f;update_outputs(now+ms);poll();}
        for(int ms=2700;ms<=5100;ms+=100){update_outputs(now+ms);poll();}
        launch_report.close();
        const auto data=read_input_file(name);
        assert(data.find("after_up_ms")!=std::string::npos && data.find("accel_z_mps2")!=std::string::npos);
        assert(data.find("\t32\t-1\t1234567\t80\t-1\tpressed\t")!=std::string::npos);
        assert(data.find("\t1234567\t")!=std::string::npos && data.find("\t-2.500\t")!=std::string::npos);
        assert(data.find("\t80\t850\tapproach\t")!=std::string::npos && data.find("\t80\t850\tbalance\t")!=std::string::npos);
        assert(data.find("\t400\t")!=std::string::npos && data.find("\t5000\t")!=std::string::npos);
        assert(data.find("idle_drop_rpm")!=std::string::npos && data.find("launch_ms")==std::string::npos);
        assert(std::count(data.begin(),data.end(),'\n')>=160 && data.size()<256*1024);
        assert(DeleteFileW(name));
        now+=5200;pedals={};
        puts("PASS: dense launch TSV, physics time, acceleration, idle feedback, six launches isolated from road shifts");
    }
    // Captured .22 first-gear launch at 50% throttle. At +422 ms the
    // command was already 7% (ATS's fully engaged range), then 422 rpm.
    setup(1,2174,0);
    struct Point {int t;float rpm,kmh;};
    const Point trace[]={{0,2174,0},{125,2602,0},{187,2823,0},{328,2453,.4f},{422,1856,1.3f},{500,422,3.4f}};
    // The .22 report is sparse. Interpolate telemetry only, never the output.
    unsigned i=1;
    for(int ms=10;ms<=500;ms+=10){
        while(trace[i].t<ms)++i;
        const auto &a=trace[i-1],&b=trace[i];
        const float fraction=float(ms-a.t)/(b.t-a.t);
        engine_rpm=a.rpm+(b.rpm-a.rpm)*fraction;
        speed=(a.kmh+(b.kmh-a.kmh)*fraction)/3.6f;
        update_outputs(now+ms);poll();
        if(ms==320)assert(pedal>=.22f && pedal<=.35f);
        if(ms>=400)assert(pedal>=.35f && pedal<=.53f);
        if(ms==420)assert(!strcmp(controls.release.phase,"recover"));
    }
    engine_rpm=1650;speed=4.5f;
    for(int ms=516;ms<=1856;ms+=16){update_outputs(now+ms);poll();}
    assert(pedal==0);now+=2000;
    puts("PASS: .22 stall trace stays above the effective bite with falling RPM");
    // With no gas the first-gear load must remain bounded by the RPM
    // feedback, even far past the old 950 ms and 3 s deadlines.
    for(int drop:{40,80,120})for(int dt:{8,16,33,50}){
        drop_rpm=drop;
        setup(1,867,0,false);
        assert(pedal==1 && controls.release.first.idle==867.f);
        int ms=0;
        for(;ms<6000;){
            ms+=dt;
            engine_rpm=ms<350?867.f:867.f-drop;
            speed=std::min(1.5f,ms*.0004f);
            update_outputs(now+ms);poll();
            assert(pedal>0 && gas_axis==0);
            if(ms>=450)assert(pedal>=.45f && pedal<=.70f);
        }
        // Rolling backwards at the same speed must not qualify for lock.
        speed=-4.5f;
        for(int i=0;i<8;i++){ms+=dt;update_outputs(now+ms);poll();}
        assert(pedal>.4f);
        // When the shaft catches up, complete the stroke exactly once.
        speed=engine_rpm/243.f;
        for(int i=0;i<50;i++){
            const float previous=pedal;
            ms+=dt;update_outputs(now+ms);poll();
            assert(pedal<=previous);
        }
        assert(!pedal && current()==Idle);
        engine_rpm=590;speed=1.5f;brake=.2f;pedals.brake=20;
        update_outputs(now+ms+dt);poll();assert(!pedal);
        brake=0;pedals={};now+=ms+dt;
    }
    drop_rpm=80;
    // .24 trial 26: 867 rpm, no gas or brake. At +250 ms the old
    // request was 31%, continuing towards a stall at +359 ms.
    setup(1,867,0,false);
    const Point coast[]={{31,867,0},{78,867,0},{109,867,0},{140,867,0},{172,863,0},
        {203,843,.003f},{234,797,.02f},{250,754,.044f},{265,704,.078f},{297,598,.185f}};
    float light_contact=0;
    for(const auto &p:coast){
        speed=p.kmh/3.6f;engine_rpm=p.rpm;
        update_outputs(now+p.t);poll();assert(gas_axis==0);
        if(p.t==172){light_contact=pedal;assert(pedal>=.54f && pedal<=.60f);}
        if(p.t>=250)assert(pedal>light_contact && pedal>=.59f);
    }
    assert(!strcmp(controls.release.phase,"recover"));
    pressed_keys[VK_LMENU]=true;update_outputs(now+320);poll();assert(pedal==1);
    now+=400;
    // .24 trial 27: the engine and driveline meet around 12 km/h.
    // Once locked, lifting W and lightly braking must not open the pedal.
    setup(1,3024,0);
    for(int ms=20;ms<=800;ms+=20){
        engine_rpm=std::max(1083.f,3024.f-2.45f*ms);
        speed=ms*.0031f;
        update_outputs(now+ms);poll();
    }
    assert(pedal>0);
    engine_rpm=820;speed=11.592f/3.6f;
    for(int ms=820;ms<=1120;ms+=20){update_outputs(now+ms);poll();}
    assert(!pedal);
    pressed_keys[w]=false;engine_rpm=1665;speed=24.71f/3.6f;
    update_outputs(now+1160);poll();assert(!pedal);
    now+=1200;
    puts("PASS: Viper idle roll, .24 zero-gas and rolling traces, rollback, sync and no autonomous re-press");
    // A bare tap must not drop an unfinished release to zero, even if
    // ATS is still reporting the old gear under load.
    setup(1,1550,0);
    update_outputs(now+50);poll();
    pressed_keys[VK_LSHIFT]=true;update_outputs(now+100);poll();
    pressed_keys[VK_LSHIFT]=false;update_outputs(now+150);poll();
    assert(pedal>=.51f && pedal<=.57f);
    update_outputs(now+200);poll();assert(pedal>=.44f && pedal<=.50f);
    pressed_keys[VK_LMENU]=true;update_outputs(now+220);poll();assert(pedal==1 && lever.gear==1);
    now+=300;
    setup(1,1600,0);
    for(int i=1;i<=6;++i){update_outputs(now+i*50);poll();}
    float bite=pedal;
    engine_rpm=960;
    update_outputs(now+350);poll();
    assert(pedal>bite && pedal<=bite+.10f);
    engine_rpm=2100;speed=2;
    for(int i=8;i<=26;++i){
        speed=std::min(5.f,speed+.25f);
        update_outputs(now+i*50);poll();
    }
    assert(pedal==0);now+=1400;
    puts("PASS: responsive first gear, low RPM recovery and progressive bite at 8/16/33/50 ms");
    {
        constexpr int gear=-1;
        setup(gear,1020,0,false);
        assert(pedal==1);
        for(int i=1;i<=38;++i){
            float before=pedal;
            update_outputs(now+i*50);poll();
            assert(pedal<=before && before-pedal<=.06f);
            if(i==12)assert(pedal>.5f && pedal<.9f);
        }
        assert(pedal==0);
        now+=1900;
        setup(gear,1980.f,0);
        assert(pedal>.75f);
        for(int i=1;i<=6;++i){
            update_outputs(now+i*50);poll();
        }
        assert(pedal>.60f && pedal<.9f);
        float before=pedal;
        engine_rpm=1050;
        update_outputs(now+350);poll();
        assert(pedal>=before);
        // Re-depress during the ramp. No delayed engagement afterwards.
        pressed_keys[VK_LMENU]=true;update_outputs(now+370);poll();assert(pedal==1);
        update_outputs(now+800);poll();assert(pedal==1);
        pressed_keys[VK_LMENU]=false;update_outputs(now+850);poll();
        engine_rpm=2100;speed=gear*6.f;
        for(int i=1;i<=20;++i){
            float previous=pedal;
            update_outputs(now+850+50*i);poll();
            assert(pedal<=previous && previous-pedal<=.13f);
        }
        assert(pedal==0 && current()==Idle);
        now+=1900;
    }
    setup(1,1050,0);
    for(int i=1;i<=70;++i){
        update_outputs(now+i*50);poll();
    }
    assert(pedal>0); // no timed dump while the car is still stopped
    speed_valid=false;
    update_outputs(now+3550);poll();assert(pedal==0); // loss of telemetry cancels the launch
    now+=3600;
    setup(0,2000,0);assert(pedal==0);
    setup(2,2000,0);assert(pedal==1);
    setup(1,2200,10);assert(pedal==1);
    setup(1,0,0);assert(pedal==0);
    setup(1,2300,0);
    pressed_keys[w]=false;update_outputs(now+10);
    for(int i=1;i<=40;++i){
        float before=pedal;
        speed=std::min(5.f,i*.25f);
        update_outputs(now+10+i*50);poll();
        assert(pedal<=before && before-pedal<=.34f);
    }
    assert(pedal==0);
    // When the real lever still reports the old gear, a fast Shift + Alt-up
    // must not drop the clutch before the new gear arrives.
    setup(2,2300,15);
    pressed_keys[VK_LMENU]=true;update_outputs(now+20);poll();
    pressed_keys[VK_LSHIFT]=true;update_outputs(now+50);poll();
    pressed_keys[VK_LSHIFT]=pressed_keys[VK_LMENU]=false;
    engine_gear=0;update_outputs(now+80);poll();assert(pedal==1);
    update_outputs(now+140);poll();assert(pedal==1);
    engine_gear=3;update_outputs(now+180);poll();assert(pedal==1);
    update_outputs(now+270);poll();assert(pedal==.5f);
    pressed_keys[VK_LMENU]=true;update_outputs(now+280);poll();assert(pedal==1);
    update_outputs(now+400);poll();assert(pedal==1);
    now+=450;
    // Downshift with W coming back just after clutch release.
    setup(4,2400,25,false);
    pressed_keys[VK_LMENU]=true;update_outputs(now+20);poll();
    pressed_keys[VK_LCONTROL]=true;update_outputs(now+50);poll();
    pressed_keys[VK_LCONTROL]=pressed_keys[VK_LMENU]=false;
    engine_gear=3;update_outputs(now+80);poll();assert(pedal==1 && lever.gear==3);
    pressed_keys[w]=true;update_outputs(now+130);poll();assert(pedal>=.8f && pedal<=.82f);
    update_outputs(now+230);poll();assert(pedal<=.08f);
    update_outputs(now+260);poll();assert(pedal==0);
    now+=300;
    // Missing engagement feedback never holds the clutch indefinitely.
    setup(3,2200,15);
    pressed_keys[VK_LMENU]=true;update_outputs(now+20);poll();
    pressed_keys[VK_LSHIFT]=true;update_outputs(now+50);poll();
    pressed_keys[VK_LSHIFT]=pressed_keys[VK_LMENU]=false;
    for(int ms:{80,180,330,340}){update_outputs(now+ms);poll();assert(pedal==1);}
    update_outputs(now+430);poll();assert(pedal==.5f);
    update_outputs(now+520);poll();assert(pedal==0);
    now+=550;
    puts("PASS: T56 gears 1-6 and R with/without W, 8/16/33/50 ms frames, late gear confirmation and re-press");
    setup(1,2700,0);power_axis_until=0;poll();assert(pedal==0);
    setup(1,2700,0);power_input_activity(0,nullptr);poll();assert(pedal==0);
    setup(1,2700,0);activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);poll();assert(pedal==0);
    activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);
    setup(1,2700,0);vehicle("other");poll();assert(pedal==0);
    pressed_keys[w]=false;vehicle();
    puts("PASS: H Viper launch, RPM recovery, W release, timeout, immediate re-press, speed, pause and vehicle isolation");
}

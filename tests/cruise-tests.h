#pragma once
static void cruise_frame(float kmh,float target,int gear=7,float rpm=2348,float throttle=.466f){
    frame_start(0,nullptr,nullptr);
    auto send=[](intptr_t channel,float n){
        scs_value_t raw{};raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=n;
        sample("",0,&raw,(void*)channel);
    };
    send(0,kmh/3.6f);send(1,0);send(2,0);send(3,0);send(5,rpm);send(6,0);send(7,throttle);
    engine_gear=gear;pedals.running=1;pedals.parking=0;
    send(12,target/3.6f);send(13,0);
    scs_value_t raw{};raw.type=SCS_VALUE_TYPE_bool;
    sample("",0,&raw,(void*)14);raw.type=SCS_VALUE_TYPE_u32;sample("",0,&raw,(void*)15);
}
static void test_adaptive(int (**probes)(void*),unsigned char *actor,float &program){
    auto old=program;
    actor[0x204]=1;
    auto expect=[&](bool active){
        update_outputs(GetTickCount64());
        assert(read_mode(&program)==program);
        for(unsigned i=0;i<3;i++)assert(probes[i](actor)==int(active));
        scs_input_event_t out{};
        while(power_input_event(&out,0,nullptr)==SCS_RESULT_ok)
            assert(out.input_index<2 && out.value_float.value==0);
    };
    auto check=[&](float kmh,float target,bool active){cruise_frame(kmh,target);expect(active);};
    for(float setting:{10.f,3.f,roadtrip::high_power}){
        ::selected=program=setting;
        check(92,100,false);check(93,100,true);check(92,100,true);check(91.9f,100,false);
        check(108,100,false);check(107,100,true);check(108,100,true);check(108.1f,100,false);
        check(100,100,true);check(92.5f,100,true);check(46.25f,50,false);
        check(50,50,true);check(50,0,false);check(50,50,true);
        cruise_frame(50,50);clutch_effective=100;expect(true);
        cruise_frame(50,50);clutch_input=100;expect(false);
        cruise_frame(50,50);pedals.throttle=20;expect(false);
        cruise_frame(50,50);brake=.4f;expect(false);
        cruise_frame(50,50);pedals.parking=1;expect(false);
        cruise_frame(50,50);pedals.running=0;expect(false);
        cruise_frame(50,50,0);expect(false);cruise_frame(50,50,-1);expect(false);
        cruise_frame(50,50);speed_valid=false;expect(false);
        check(100,100,true);frame_start(0,nullptr,nullptr);expect(false);
        check(100,100,true);power_axis_until=0;
        assert(read_mode(&program)==program && !probes[0](actor));
    }
    motor_registered=retarder_registered=true;
    cruise_frame(100,100);cruise_inputs.effective_brake=.01f;expect(false);
    cruise_frame(100,100);cruise_inputs.motor=1;expect(false);
    cruise_frame(100,100);cruise_inputs.retarder=1;expect(false);
    cruise_frame(100,100);cruise_inputs.retarder=-1;expect(false);
    cruise_frame(100,100);cruise_inputs.effective_brake=-1;expect(false);
    cruise_frame(100,100);cruise_inputs.target=NAN;expect(false);
    check(100,100,true);
    ::selected=program=3;check(92.5f,100,false);
    check(100,100,true);activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);assert(!probes[0](actor));
    activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);check(92.5f,100,false);
    motor_registered=retarder_registered=false;
    ::selected=program=old;
    for(float setting:{0.f,1.f}){::selected=program=setting;check(100,100,false);}
    ::selected=program=old;
    for(auto type:{Shifter::Unknown,Shifter::Manual}){shifter=type;check(100,100,false);}
    shifter=Shifter::Automatic;check(100,100,true);
    reset_controls();assert(!probes[0](actor));frame_start(0,nullptr,nullptr);
    puts("PASS: 7/8 percent cruise band, all modes, new target, input isolation, no added throttle");
}
static void test_cruise_cost(){
    roadtrip::CruiseLogic control;
    roadtrip::Drivetrain car;
    car.limit=6500;car.idle=850;car.count=2;car.ratio[0]=1;car.ratio[1]=.854f;
    roadtrip::CruiseSample data{29.f,29.f,10,2348,1,47,0};
    LARGE_INTEGER start{},end{},freq{};
    DWORD before=0,after=0;
    assert(GetProcessHandleCount(GetCurrentProcess(),&before) && QueryPerformanceFrequency(&freq));
    QueryPerformanceCounter(&start);
    unsigned active=0,up=0;
    constexpr unsigned count=1000000;
    for(unsigned i=1;i<=count;++i){
        data.load=45+i%6;
        data.speed=29.f+(i%5)*.01f;
        active+=control.update(16ull*i,data,car,i%400!=0,true);
        if(control.hint){assert(control.hint==1);control.sent(16ull*i);++up;}
    }
    QueryPerformanceCounter(&end);
    assert(active==count-count/400 && up==count/400);
    assert(GetProcessHandleCount(GetCurrentProcess(),&after) && after==before);
    printf("PASS: %u cruise decisions on stand (%u rises), %.1f ns/decision, data %zu bytes, handles %lu -> %lu\n",
        count,up,(end.QuadPart-start.QuadPart)*1e9/freq.QuadPart/count,sizeof(control)+sizeof(car),before,after);
}
static void test_load(){
    using namespace roadtrip;
    Drivetrain car;
    car.limit=6500;car.count=3;car.ratio[0]=1.4f;car.ratio[1]=1;car.ratio[2]=.854f;
    CruiseSample drive{29.06f,29.06f,10,2348,2,47,0};
    CruiseLogic policy;
    uint64_t now=0;
    auto tick=[&](CruiseSample s,bool enable=true){
        now+=50;return policy.update(now,s,car,enable,true);
    };
    auto hold=[&](CruiseSample s){
        policy={};
        for(int i=0;i<40;++i){assert(tick(s));assert(!policy.hint);}
        now+=49;
        assert(policy.update(now,s,car,true,true) && !policy.hint); // 1999 ms
        assert(policy.update(++now,s,car,true,true));              // 2000 ms
        return policy.hint;
    };
    assert(!hold(drive)); // no idle sample from this vehicle yet
    for(int i=0;i<=12;++i)car.observe_idle(50*i,800,true);
    assert(car.idle==800);
    assert(hold(drive)==1);
    auto high=drive;high.load=56;assert(!hold(high));
    high=drive;high.rpm=1960;assert(!hold(high)); // projected 1674, less than 5% reserve
    high=drive;high.open=50;assert(!hold(high));
    high=drive;high.gear=3;assert(!hold(high));
    high=drive;high.speed-=.4f;assert(!hold(high));
    high=drive;high.load=53;assert(hold(high)==1);
    high.mode=3;assert(!hold(high));
    high.mode=high_power;high.load=48;assert(!hold(high));
    assert(hold(drive)==1);
    high=drive;high.speed-=.2f;assert(tick(high) && !policy.hint);
    high=drive;high.load=55;assert(tick(high) && !policy.hint);
    high=drive;high.rpm=2600;assert(tick(high) && !policy.hint);
    assert(hold(drive)==1);
    policy.sent(now);
    for(int i=0;i<140;i++){assert(tick(drive));assert(!policy.hint);}
    auto next=drive;next.gear=3;next.rpm=1540;
    assert(tick(next) && !policy.hint); // delayed stock change after refusal
    assert(hold(drive)==1);policy.sent(now);
    high=drive;high.gear=0;high.open=100;assert(!tick(high));
    next.rpm=2005;assert(tick(next) && !policy.hint);
    next.rpm=1600;assert(tick(next) && !policy.hint);
    next.rpm=1599;assert(tick(next) && policy.hint==-1);
    policy.sent(now);
    assert(tick(next) && !policy.hint);
    for(int i=0;i<120;++i){assert(tick(drive));assert(!policy.hint);}
    assert(hold(drive)==1);policy.sent(now);
    next.load=0;assert(tick(next) && !policy.hint);
    next.load=90;assert(!tick(next,false));assert(tick(next) && !policy.hint);
    // Failure to obtain a still higher gear must not forfeit recovery
    // of the current one while the controller is waiting.
    car.count=4;car.ratio[3]=.75f;
    drive.rpm=2650;drive.load=32;
    assert(hold(drive)==1);policy.sent(now);
    next.rpm=2263;next.load=40;
    for(int i=0;i<=40;++i)assert(tick(next));
    assert(policy.hint==1);policy.sent(now);
    high=next;high.gear=0;high.open=100;
    assert(!tick(high));
    next.rpm=1550;
    assert(tick(next) && policy.hint==-1);
    policy.sent(now);
    assert(tick(next) && !policy.hint);
    car.count=3;drive.rpm=2348;drive.load=47;
    // A rapid return by ATS itself must not provoke another request.
    assert(hold(drive)==1);policy.sent(now);next.rpm=2005;
    assert(tick(next) && !policy.hint);
    for(int i=0;i<130;++i)assert(tick(drive) && !policy.hint);
    // Without a stable reading at rest, never learn an idle floor.
    Drivetrain cold=car;cold.idle=0;cold.candidate=0;
    for(int i=0;i<50;++i)cold.observe_idle(i*50,i%2?700:1300,true);
    assert(cold.idle==0);
    drive.rpm=1400;
    car.limit=2100;car.idle=600;assert(!hold(drive));
    drive.rpm=1580;assert(hold(drive)==1);
    car.ratio[2]=NAN;assert(!hold(drive));
    car.ratio[2]=1;assert(!hold(drive));
    drive.rpm=1580;car.ratio[2]=.854f;
    assert(hold(drive)==1);now+=250;
    assert(tick(drive) && !policy.hint);
    high=drive;high.speed=drive.target*.925f;
    now+=250;assert(!tick(high));
    high=drive;
    assert(hold(drive)==1);policy.sent(now);
    high.gear=3;high.rpm=1100;high.open=90;
    assert(tick(high) && !policy.hint);
    high.open=0;assert(tick(high) && policy.hint==-1);
    car.observe_idle(now,650,false);assert(car.idle==600);
    puts("PASS: measured idle, two seconds, load reserve, ratio, 2x floor, refusal, rollback and vehicle isolation");
}

// Synthetic vehicle/gearbox configuration, independent of model or brand.
static void test_hint_events(){
    scs_named_value_t data[6]{};
    data[0].name="gears.forward";data[0].value.type=SCS_VALUE_TYPE_u32;data[0].value.value_u32.value=3;
    float values[]={1.4f,1.f,.854f,6500.f};
    for(unsigned i=0;i<4;i++){
        auto &attr=data[i+1];attr.name=i==3?"rpm.limit":"forward.ratio";
        attr.index=i;attr.value.type=SCS_VALUE_TYPE_float;attr.value.value_float.value=values[i];
    }
    scs_telemetry_configuration_t config{"truck",data};
    auto configure=[&](){configuration(SCS_TELEMETRY_EVENT_configuration,&config,nullptr);};
    configure();assert(drivetrain.count==3 && !drivetrain.idle);
    data[2].index=0;configure();assert(!drivetrain.count);data[2].index=1;
    data[3].value.value_float.value=0;configure();assert(!drivetrain.count);
    data[3].value.value_float.value=.854f;config.id="car";configure();
    assert(drivetrain.count==3 && !drivetrain.idle);
    const auto old=gears;
    gears.higher=roadtrip::parse_keyboard_binding("mix gearuphint `semantical.gearuphint?0`","gearuphint");
    gears.lower=roadtrip::parse_keyboard_binding("mix geardownhint `semantical.geardownhint?0`","geardownhint");
    assert(gears.higher.semantic && gears.lower.semantic);
    const auto first=SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame;
    scs_input_event_t out{};
    auto poll=[&](unsigned flags=0){return power_input_event(&out,flags,nullptr);};
    auto pulse=[&](unsigned i,bool value){
        assert(poll(first)==SCS_RESULT_ok && out.input_index==i && out.value_bool.value==value);
        assert(poll()==SCS_RESULT_not_found);
    };
    float prev=selected;selected=10.f;
    auto prepare=[&](bool ready=true){
        reset_controls();
        const uint64_t now=GetTickCount64();
        for(int i=0;i<=40;++i){
            cruise_frame(104.61f,104.61f,2);
            update_outputs(now-2000+50*i);
        }
        assert(current()==Cruise && cruise.hint==int(ready));
    };
    prepare(false);
    uint64_t start=GetTickCount64()-4000;
    for(int i=0;i<=12;++i){
        cruise_frame(0,0,0,800,0);update_outputs(start+i*50);
    }
    assert(drivetrain.idle==800);
    prepare();frame_start(0,nullptr,nullptr);pulse(4,true);
    cruise_frame(104.61f,104.61f,3,2005);update_outputs(GetTickCount64());
    pulse(4,false);
    cruise_frame(104.61f,104.61f,3,1590);update_outputs(GetTickCount64());
    pulse(5,true);pulse(5,false);assert(poll(first)==SCS_RESULT_not_found);
    prepare();pulse(4,true);pulse(4,false);
    cruise_frame(104.61f,104.61f,3,1550);update_outputs(GetTickCount64());
    assert(cruise.hint==-1);
    pressed_keys['S']=true;
    assert(poll(first)==SCS_RESULT_not_found);
    pressed_keys['S']=false;
    assert(current()==Idle && !cruise.owned);
    cruise_frame(104.61f,104.61f,3,1550);update_outputs(GetTickCount64());
    assert(poll(first)==SCS_RESULT_not_found);
    prepare();layout_calls=0;
    for(int i=0;i<20;i++){cruise_frame(104.61f,104.61f,2);update_outputs(GetTickCount64());}
    assert(!layout_calls);
    prepare();pressed_keys['S']=true;assert(poll(first)==SCS_RESULT_not_found);
    pressed_keys['S']=false;assert(poll(first)==SCS_RESULT_not_found);
    prepare();focused=false;assert(poll(first)==SCS_RESULT_not_found);focused=true;
    prepare();cruise.last-=200;assert(poll(first)==SCS_RESULT_not_found);
    prepare();cruise_frame(100,103,2);assert(poll(first)==SCS_RESULT_not_found);
    prepare();cruise_frame(100,104.61f,3);assert(poll(first)==SCS_RESULT_not_found);
    prepare();scs_value_t raw{};raw.type=SCS_VALUE_TYPE_float;raw.value_float.value=.12f;
    sample("",0,&raw,(void*)13);assert(poll(first)==SCS_RESULT_not_found);
    prepare();pressed_keys['W']=pressed_keys[VK_LMENU]=true;
    assert(poll(first)==SCS_RESULT_not_found);
    update_outputs(GetTickCount64());assert(current()==Power);
    pressed_keys['W']=pressed_keys[VK_LMENU]=false;
    prepare();pulse(4,true);activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);
    pulse(4,false);activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);
    auto saved=brake_binding;
    brake_binding={};
    reset_controls();
    for(int i=0;i<=40;++i){
        cruise_frame(104.61f,104.61f,2);
        update_outputs(GetTickCount64()-2000+i*50);
    }
    assert(!cruise.hint && current()==Cruise);
    brake_binding=saved;
    gears.higher.semantic=false;prepare(false);gears=old;
    configure();assert(!drivetrain.idle && current()==Idle);
    selected=prev;frame_start(0,nullptr,nullptr);
    puts("PASS: vehicle config, actual hint SDK edges, mid-frame cancellation, pause, lower and refused routes");
}

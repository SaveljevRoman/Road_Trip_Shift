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
    assert(tick()==1);
    auto now=GetTickCount64();
    auto keys=[&](bool alt,bool up,bool lower,bool n=false){
        pressed_keys[VK_LMENU]=alt;pressed_keys[VK_LSHIFT]=up;pressed_keys[VK_LCONTROL]=lower;
        pressed_keys['N']=n;update_outputs(now);
    };
    speed_valid=true;speed=0;engine_gear=0;
    keys(false,false,false);
    keys(false,true,false);assert(tick()==1);
    keys(false,false,false);keys(true,true,false);
    assert(tick()==256 && b.box[0xdc]==0 && current()==Clutch);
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
        pressed_keys[VK_LMENU]=false;
        update_outputs(now+300);poll();
        now+=300;
    };
    // Check the emitted SDK axis, including its first and last sample.
    // No pedal jump at Alt-up, with or without W and at different frame rates.
    for(int gear:{2,3,4,5,6,1,-1})for(bool gas:{false,true})for(int dt:{8,16,33,50}){
        setup(gear,2200,gear==-1?6.f:18.f,gas);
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
    for(int gear:{1,-1}){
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
        setup(gear,gear==1?3495.f:1980.f,0);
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
    assert(pedal==0); // bounded even if the car fails to move
    now+=3600;
    setup(0,2000,0);assert(pedal==0);
    setup(2,2000,0);assert(pedal==1);
    setup(1,2200,10);assert(pedal==1);
    setup(1,0,0);assert(pedal==0);
    setup(1,2300,0);
    pressed_keys[w]=false;update_outputs(now+10);
    for(int i=1;i<=40;++i){
        float before=pedal;
        update_outputs(now+10+i*50);poll();
        assert(pedal<=before && before-pedal<=.06f);
    }
    assert(pedal==0);
    // When the real lever still reports the old gear, a fast Shift + Alt-up
    // must not drop the clutch before the new gear arrives.
    setup(2,2300,15);
    pressed_keys[VK_LMENU]=true;update_outputs(now+20);poll();
    pressed_keys[VK_LSHIFT]=true;update_outputs(now+50);poll();
    pressed_keys[VK_LSHIFT]=pressed_keys[VK_LMENU]=false;
    engine_gear=0;update_outputs(now+80);poll();assert(pedal==1);
    engine_gear=3;update_outputs(now+140);poll();assert(pedal>.9f);
    update_outputs(now+260);poll();assert(pedal>.6f && pedal<1);
    pressed_keys[VK_LMENU]=true;update_outputs(now+280);poll();assert(pedal==1);
    now+=300;
    puts("PASS: T56 gears 1-6 and R with/without W, 8/16/33/50 ms frames, late gear confirmation and re-press");
    setup(1,2700,0);power_axis_until=0;poll();assert(pedal==0);
    setup(1,2700,0);power_input_activity(0,nullptr);poll();assert(pedal==0);
    setup(1,2700,0);activity(SCS_TELEMETRY_EVENT_paused,nullptr,nullptr);poll();assert(pedal==0);
    activity(SCS_TELEMETRY_EVENT_started,nullptr,nullptr);
    setup(1,2700,0);vehicle("other");poll();assert(pedal==0);
    pressed_keys[w]=false;vehicle();
    puts("PASS: H Viper launch, RPM recovery, W release, timeout, immediate re-press, speed, pause and vehicle isolation");
}

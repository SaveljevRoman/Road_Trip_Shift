// Road Trip Shift • ATS Windows x64
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include "scssdk_telemetry.h"
#include "scssdk_input.h"
#include "common/scssdk_telemetry_common_configs.h"
#include "controls.h"
#include "cruise.h"
#include "clutch_report.h"
#include "ats/keyboard_binding.h"
#include "../viper_t56_dx11/road_trip_shift/visual.hpp"

static constexpr auto VERSION="0.6.0 experimental";
static HMODULE module_handle;
static scs_log_t game_log;
static void log(const char *fmt,...) {
    if(!game_log)return;
    char line[512];
    va_list ap;va_start(ap,fmt);vsnprintf(line,sizeof line,fmt,ap);va_end(ap);
    game_log(SCS_LOG_TYPE_message,line);
}

// Power alone overrides the native program. H gear selection and clutch are gated separately.
enum Request : unsigned char {Idle,Power,Clutch,Cruise};
enum class Shifter {Unknown,Automatic,Manual};
static Shifter shifter=Shifter::Unknown;
static const char *shifter_label="?";
static Shifter last_shifter=Shifter::Unknown;
static std::atomic<Request> request{Idle};
static std::atomic<bool> power_device_active{};
static std::atomic<ULONGLONG> power_axis_until{};
static std::atomic<uintptr_t> brake_actor{};
static constexpr int min_brake=10,default_brake=20,max_brake=40;
static std::atomic<int> brake_tenths{default_brake};
static bool foreground,paused=true,enabled=true,patched,power_device_registered,ignition_available;
static roadtrip::KeyboardBinding keyboard_binding,brake_binding,start_binding;
#include "ats/keyboard.h"
#include "ats/hooks.h"

static roadtrip::NativeHud hud;
static uintptr_t shown;
static ULONGLONG hide_at;
static std::wstring ini;
static unsigned kick_key,clutch_key,interval=300;
static bool boost_enabled=true,waiting;
enum class Menu {Closed,Home,Kickdown,Brake,Clutch,Launch};
static int drop_rpm=roadtrip::default_drop_rpm,draft_launch=roadtrip::default_drop_rpm;
static Menu menu=Menu::Closed;
static int draft_brake=default_brake;
static int delivered[4]={-1,-1,0,0}; // two axes in percent, two ignition buttons
static std::atomic<int> start_target{};
static std::atomic<int> clutch_target{};
static roadtrip::PedalSample pedals;
// The optional display and automatic clutch report never drive the controls.
static roadtrip::ClutchReport clutch_report;
static roadtrip::LaunchReport launch_report;
static char model_id[64]="?";
static bool visual_viper;
static int engine_gear=INT_MIN;
static float engine_rpm=-1;
static ULONGLONG check_until,check_next;
static int clutch_input=-1,clutch_effective=-1;
static roadtrip::Controls controls;
static roadtrip::Drivetrain drivetrain;
static roadtrip::CruiseLogic cruise;
static roadtrip::CruiseInputs cruise_inputs;
static bool motor_registered,retarder_registered,hints_available;
static unsigned hint_button;
static float speed,brake,selected;
static bool speed_valid,brake_sample,selected_valid;
struct Shortcuts {
    unsigned modifier=VK_CONTROL,edit=VK_F8,toggle=VK_F10,reload=VK_F11;
    bool reserved(unsigned key)const{
        return key && (key==edit || key==toggle || key==reload || key==modifier ||
            (modifier==VK_CONTROL && (key==VK_LCONTROL || key==VK_RCONTROL)) ||
            (modifier==VK_SHIFT && (key==VK_LSHIFT || key==VK_RSHIFT)) ||
            (modifier==VK_MENU && (key==VK_LMENU || key==VK_RMENU)));
    }
    void load(){
        *this={};
        auto read=[](const wchar_t *field,unsigned fallback){
            unsigned key=GetPrivateProfileIntW(L"shortcuts",field,fallback,ini.c_str());
            return key>=8 && key<=254 && key!=VK_LWIN && key!=VK_RWIN?key:0;
        };
        modifier=read(L"modifier_vk",modifier);
        edit=read(L"menu_vk",edit);
        toggle=read(L"toggle_vk",toggle);
        reload=read(L"reload_vk",reload);
        if(!modifier || edit==modifier)edit=0;
        if(!modifier || toggle==modifier || toggle==edit)toggle=0;
        if(!modifier || reload==modifier || reload==edit || reload==toggle)reload=0;
    }
};
static Shortcuts shortcuts;
static roadtrip::Shortcut edit_key,toggle_key,reload_key;

static void hide() {
    if(shown && hud.manager()==shown)hud.expire(shown);
    shown=hide_at=0;
}
static bool show(const char *message,bool persistent=false) {
    auto manager=hud.manager();
    if(!manager || !hud.show(manager,message))return false;
    shown=manager;
    hide_at=persistent?0:GetTickCount64()+2200;
    return true;
}
static void check_clutch(ULONGLONG now) {
    if(!check_until)return;
    if(now>=check_until){check_until=0;return;}
    if(now<check_next)return;
    check_next=now+250;
    auto percent=[](int v){return v<0?std::string("?"):std::to_string(v)+"%";};
    char text[256];
    snprintf(text,sizeof text,"%s  Кл %d  Запр %d  SDK %s  Вход %s  Факт %s",
             shifter_label,int(down(clutch_key)),int(current()==Clutch),
             delivered[1]<0?"?":delivered[1]?"1":"0",
             percent(clutch_input).c_str(),percent(clutch_effective).c_str());
    show(text);
}
static void show_shifter() {
    if(shifter==Shifter::Automatic)show("<color value=60AAFFFF>КПП: Автомат</color>");
    if(shifter==Shifter::Manual)show("<color value=FFBA50FF>КПП: Механика</color>");
}
static void show_program() {
    if(!selected_valid)return;
    if(std::fabs(selected-10.f)<0.001f)show("<color value=60D080FF>КПП: Economy</color>");
    else if(std::fabs(selected-3.f)<0.001f)show("<color value=60AAFFFF>КПП: Normal</color>");
    else if(std::fabs(selected-roadtrip::high_power)<0.001f)show("<color value=FF6666FF>КПП: High Power</color>");
    else show(std::fabs(selected)<0.001f?"КПП: адаптация выкл.":"КПП: другой режим");
}
// The H slot is a persistent lever position. Only a settled slot confirmed
// by this vehicle may outlive a pause. No pedal, tap, retry or starter does.
struct PausedLever {
    uintptr_t owner=0;
    int gear=0;
    bool from_pause=false;
    ULONGLONG until=0;
};
static PausedLever saved_lever;
static int settled_gear;
static void forget_lever(){
    menu_slot.box=0;
    saved_lever={};
}
static void remember_lever(){
    // The device callback can arrive between frame_start and the gear
    // sample. Only the last completed, coupled frame can confirm a slot.
    if(saved_lever.owner || paused || !enabled || !foreground || !power_device_active ||
       !h_mode || !t56 || !h_applied || !t56_actor || h_owner!=t56_actor ||
       h_available!=t56_actor || !lever.engaged || lever.trying || clutch_target ||
       controls.release.held || !settled_gear || settled_gear!=lever.gear ||
       h_gear!=settled_gear || (engine_gear!=INT_MIN && engine_gear!=settled_gear))return;
    saved_lever={t56_actor,settled_gear,false,GetTickCount64()+250};
    menu_slot.actor=t56_actor;
    menu_slot.until=saved_lever.until;
    menu_slot.box=h_applied_box.load();
}
// Re-arm normal input only on the same player and gearbox. The menu slot
// bridges earlier native polls, including a temporarily missing SDK device.
static void prime_lever(){
    if(paused || !power_device_active || !saved_lever.from_pause)return;
    const auto actor=saved_lever.owner;
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    const auto player=player_brake_owner();
    if(GetTickCount64()>=saved_lever.until || !enabled || !foreground || pid!=GetCurrentProcessId() ||
       !h_mode || !t56 || !h_hook_ready || !clutch_key || !menu_slot.box || actor!=t56_actor ||
       (player && actor!=player)){
        forget_lever();return;
    }
    if(!player || actor!=h_available)return;
    h_gear=saved_lever.gear;h_until=saved_lever.until;h_owner=actor;
}
static void reset_controls(bool keep_lever=false) {
    rts_visual::clear();
    if(!keep_lever)forget_lever();
    settled_gear=0;
    clutch_report.cancel();launch_report.cancel();release_h();
    request=Idle;power_axis_until=0;clutch_target=0;start_target=0;
    brake_actor=0;controls={};cruise={};drivetrain.candidate=0;
}
static void leave_drive(bool keep_lever=false) {
    reset_controls(keep_lever);
    menu=Menu::Closed;waiting=false;
    edit_key={};toggle_key={};reload_key={};
    hide();
}
static int read_brake(int fallback) {
    wchar_t text[16]={};
    GetPrivateProfileStringW(L"input",L"brake_intensity",L"",text,16,ini.c_str());
    // Store decimal tenths without depending on the Windows locale.
    if(text[0]<L'1' || text[0]>L'4')return fallback;
    int value=10*(text[0]-L'0');
    if(text[1]){
        if((text[1]!=L'.' && text[1]!=L',') || text[2]<L'0' || text[2]>L'9' || text[3])return fallback;
        value+=int(text[2]-L'0');
    }
    return value<=max_brake?value:fallback;
}
static bool save_brake(int value) {
    if(value<min_brake || value>max_brake)return false;
    wchar_t text[8];
    swprintf(text,8,L"%d.%d",value/10,value%10);
    if(!WritePrivateProfileStringW(L"input",L"brake_intensity",text,ini.c_str()) ||
       read_brake(-1)!=value)return false;
    brake_tenths=value;
    return true;
}
static bool valid_launch(int value){
    return value>=roadtrip::min_drop_rpm && value<=roadtrip::max_drop_rpm && value%roadtrip::drop_step_rpm==0;
}
static bool save_launch(int value){
    if(!valid_launch(value) || !WritePrivateProfileStringW(L"input",L"idle_drop_rpm",
       std::to_wstring(value).c_str(),ini.c_str()) ||
       GetPrivateProfileIntW(L"input",L"idle_drop_rpm",0,ini.c_str())!=unsigned(value))return false;
    drop_rpm=value;return true;
}
static void load_settings() {
    const auto old=shortcuts;
    shortcuts.load();
    if(old.edit!=shortcuts.edit || old.modifier!=shortcuts.modifier)edit_key={};
    if(old.toggle!=shortcuts.toggle || old.modifier!=shortcuts.modifier)toggle_key={};
    if(old.reload!=shortcuts.reload || old.modifier!=shortcuts.modifier)reload_key={};
    const int drop=GetPrivateProfileIntW(L"input",L"idle_drop_rpm",0,ini.c_str());
    drop_rpm=valid_launch(drop)?drop:roadtrip::default_drop_rpm;
    brake_tenths=read_brake(default_brake);
    // Older modifiers and unrelated sections never supply a key.
    kick_key=GetPrivateProfileIntW(L"commands",L"kickdown_vk",0,ini.c_str());
    if(kick_key>254)kick_key=0;
    clutch_key=GetPrivateProfileIntW(L"commands",L"clutch_vk",0,ini.c_str());
    if(clutch_key>254)clutch_key=0;
    interval=std::clamp(GetPrivateProfileIntW(L"input",L"double_tap_ms",300,ini.c_str()),100u,700u);
    boost_enabled=GetPrivateProfileIntW(L"input",L"brake_boost",1,ini.c_str())!=0;
    reset_controls();
}
static bool save_key(unsigned key,Menu action=Menu::Kickdown) {
    const bool clutch=action==Menu::Clutch;
    auto name=clutch?L"clutch_vk":L"kickdown_vk";
    if(!WritePrivateProfileStringW(L"commands",name,std::to_wstring(key).c_str(),ini.c_str()) ||
       GetPrivateProfileIntW(L"commands",name,999,ini.c_str())!=key)return false;
    (clutch?clutch_key:kick_key)=key;
    return true;
}
static bool lever_key(unsigned key){
    return matches(gears.up,key) || matches(gears.down,key) || matches(gears.neutral,key);
}
static const char *conflict(unsigned key) {
    if(!key)return nullptr;
    if(shortcuts.reserved(key))return "Служебная клавиша";
    switch(key){
        case VK_ESCAPE: case VK_DELETE:
        case VK_LWIN: case VK_RWIN: case VK_CONTROL:
        case VK_SHIFT: case VK_MENU: return "Служебная клавиша";
    }
    if(key<8 || key>254)return "Недоступная клавиша";
    if(matches(keyboard_binding,key))return "Эта клавиша занята газом";
    if(matches(brake_binding,key))return "Эта клавиша занята тормозом";
    return nullptr;
}
static std::string settings_text(const char *hint) {
    const int value=menu==Menu::Brake?draft_brake:brake_tenths.load();
    const auto intensity=std::to_string(value/10)+"."+std::to_string(value%10);
    const auto key=kick_key?label(kick_key):std::string("—");
    const auto clutch=clutch_key?label(clutch_key):std::string("—");
    const char *state=!boost_enabled?" (выкл.)":!brake_hook_ready?" (недоступен)":"";
    if(menu!=Menu::Closed && *hint && menu!=Menu::Home)return hint;
    if(menu==Menu::Brake)
        return "Тормоз ["+intensity+"]"+state+"  -/+  Enter: OK  Backspace: 2.0  Esc";
    if(menu==Menu::Launch)
        return "Старт 1-й, падение ["+std::to_string(draft_launch)+" об/мин]  -/+  Enter OK  Backspace 80  Esc";
    if(menu==Menu::Kickdown)return "Кикдаун ["+key+"]  Новая клавиша / Del / Esc";
    if(menu==Menu::Clutch)return "Сцепление ["+clutch+"]  Новая клавиша / Del / Esc";
    const auto prefix=menu==Menu::Home?"1 Кикдаун [":"Кикдаун [";
    const auto middle=menu==Menu::Home?"]   2 Тормоз [":"]   Тормоз [";
    const auto last=menu==Menu::Home?"  3 Сцепление [":"  Сцепление [";
    return prefix+key+middle+intensity+"]"+state+last+clutch+"]  "+
           (menu==Menu::Home?"4 Тест   5 Старт":hint);
}
static void show_settings(const char *hint) {
    if(!show(settings_text(hint).c_str(),menu!=Menu::Closed)){
        log("Road Trip Shift: HUD unavailable");
        menu=Menu::Closed;
    }
}
// Return a notification only when the HUD needs updating.
static const char *capture() {
    unsigned candidate=0;
    for(unsigned key=8;key<255;++key){
        if(key==VK_SHIFT || key==VK_CONTROL || key==VK_MENU || !down(key))continue;
        if(candidate){waiting=true;return nullptr;}
        candidate=key;
    }
    if(!candidate){waiting=false;return nullptr;}
    if(waiting)return nullptr;
    waiting=true;
    if(candidate==VK_ESCAPE){menu=Menu::Closed;return "Отмена";}
    if(menu==Menu::Home){
        if(candidate=='4'){
            menu=Menu::Closed;
            if(check_until>GetTickCount64()){check_until=0;return "Тест выключен";}
            if(!enabled)return "Сначала включите плагин";
            check_next=0;check_until=GetTickCount64()+30000;
            return "Тест сцепления 30 с";
        }
        if(candidate=='5'){draft_launch=drop_rpm;menu=Menu::Launch;}
        else if(candidate=='1')menu=Menu::Kickdown;
        else if(candidate=='3')menu=Menu::Clutch;
        else if(candidate=='2'){draft_brake=brake_tenths.load();menu=Menu::Brake;}
        else return nullptr;
        return "";
    }
    if(menu==Menu::Launch){
        switch(candidate){
            case VK_LEFT:case VK_OEM_MINUS:case VK_SUBTRACT:
                draft_launch=std::max(roadtrip::min_drop_rpm,draft_launch-roadtrip::drop_step_rpm);return "";
            case VK_RIGHT:case VK_OEM_PLUS:case VK_ADD:
                draft_launch=std::min(roadtrip::max_drop_rpm,draft_launch+roadtrip::drop_step_rpm);return "";
            case VK_BACK:draft_launch=roadtrip::default_drop_rpm;return "";
            case VK_RETURN:
                if(!save_launch(draft_launch))return "Ошибка записи INI";
                break;
            default:return nullptr;
        }
    }else if(menu==Menu::Brake){
        switch(candidate){
            case VK_LEFT:case VK_OEM_MINUS:case VK_SUBTRACT:
                draft_brake=std::max(min_brake,draft_brake-1);return "";
            case VK_RIGHT:case VK_OEM_PLUS:case VK_ADD:
                draft_brake=std::min(max_brake,draft_brake+1);return "";
            case VK_BACK:draft_brake=default_brake;return "";
            case VK_RETURN:
                if(!save_brake(draft_brake))return "Ошибка записи INI";
                break;
            default:return nullptr;
        }
    }else if(menu==Menu::Kickdown || menu==Menu::Clutch){
        if(candidate==VK_DELETE)candidate=0;
        if(candidate && (!keyboard_binding.valid || !brake_binding.valid))
            return "Не найдены клавиши газа и тормоза";
        if(auto error=conflict(candidate))return error;
        if(menu==Menu::Clutch && lever_key(candidate))return "Клавиша занята выбором передачи";
        if(!save_key(candidate,menu))return "Ошибка записи INI";
    }else return nullptr;
    menu=Menu::Closed;
    return "Сохранено";
}
static void apply_bindings(roadtrip::BindingLoad next){
    if(next.binding.scans!=keyboard_binding.scans || next.brake_binding.scans!=brake_binding.scans ||
       next.gears.up.scans!=gears.up.scans || next.gears.down.scans!=gears.down.scans ||
       next.gears.neutral.scans!=gears.neutral.scans){
        // Profile refresh goes through an empty binding set after resume.
        // Discard pending key edges but keep the already restored H position.
        const int gear=lever.engaged && !lever.trying && !clutch_target && t56_actor &&
                       h_owner==t56_actor && h_available==t56_actor && h_gear==lever.gear &&
                       (!engine_gear || engine_gear==lever.gear) ? lever.gear:0;
        reset_controls(true);
        if(gear){lever.gear=gear;lever.engaged=true;}
        else if(saved_lever.owner)prime_lever();
    }
    keyboard_binding=std::move(next.binding);
    brake_binding=std::move(next.brake_binding);
    gears=std::move(next.gears);
    if(start_binding.scans!=next.start_binding.scans){controls.ignition={};start_target=0;}
    start_binding=std::move(next.start_binding);
}
static void refresh_keys(ULONGLONG now) {
    if(reload_bindings || now-last_binding_check>=1000){
        // Drop the previous profile before accepting any new keyboard input.
        if(reload_bindings && binding_worker.running())apply_bindings({});
        binding_worker.request(reload_bindings);
        reload_bindings=false;last_binding_check=now;
    }
    roadtrip::BindingLoad next;
    if(binding_worker.take(next))apply_bindings(std::move(next));
}

static void SCSAPIFUNC configuration(scs_event_t,const void *info,scs_context_t) {
    auto cfg=static_cast<const scs_telemetry_configuration_t*>(info);
    if(!cfg || !cfg->id)return;
    // SDK ordering permits configuration -> paused -> frame_start.
    // Save before clearing a repeated H configuration in the same frame.
    const bool controls_event=!strcmp(cfg->id,SCS_TELEMETRY_CONFIG_controls);
    if(!controls_event && strcmp(cfg->id,"truck") && strcmp(cfg->id,"car"))return;
    rts_visual::reset();
    if(h_mode && t56)remember_lever();
    if(controls_event){
        shifter=Shifter::Unknown;shifter_label="?";h_mode=false;
        for(auto a=cfg->attributes;a && a->name;++a){
            if(strcmp(a->name,SCS_TELEMETRY_CONFIG_ATTRIBUTE_shifter_type) || a->value.type!=SCS_VALUE_TYPE_string)continue;
            const char *type=a->value.value_string.value;
            if(type && (!strcmp(type,SCS_SHIFTER_TYPE_automatic) || !strcmp(type,SCS_SHIFTER_TYPE_arcade))){
                shifter=Shifter::Automatic;shifter_label="Авто";
            }else if(type && (!strcmp(type,SCS_SHIFTER_TYPE_manual) || !strcmp(type,SCS_SHIFTER_TYPE_hshifter))){
                h_mode=!strcmp(type,SCS_SHIFTER_TYPE_hshifter);
                shifter=Shifter::Manual;shifter_label=h_mode?"H":"Секв";
            }
            break;
        }
    }else{
        drivetrain.configure(cfg->attributes);
        t56=roadtrip::viper_t56(cfg->attributes);
        const auto player=saved_lever.owner?player_brake_owner():0;
        if(!t56 || !saved_lever.owner || (player && player!=saved_lever.owner))t56_actor=0;
        strcpy(model_id,"?");
        for(auto a=cfg->attributes;a && a->name;++a)
            if(!strcmp(a->name,"id") && a->value.type==SCS_VALUE_TYPE_string && a->value.value_string.value)
                snprintf(model_id,sizeof model_id,"%.63s",a->value.value_string.value);
        visual_viper=!strcmp(model_id,"vehicle.dodge.vipergts_02") || !strcmp(model_id,"dodge.vipergts_02");
        engine_gear=INT_MIN;
    }
    // Opening the desktop can re-emit the unchanged H controls and truck.
    // The native box identity and player are checked again on every handoff.
    const bool same=saved_lever.owner && h_mode && t56 && menu_slot.box &&
                    t56_actor==saved_lever.owner;
    if(!same){h_available=0;h_reason="waiting";}
    leave_drive(same);reload_bindings=true;
    if(same)prime_lever();
}
static void SCSAPIFUNC activity(scs_event_t event,const void*,scs_context_t) {
    const bool stop=event==SCS_TELEMETRY_EVENT_paused;
    if(stop){
        remember_lever();
        if(saved_lever.owner && menu_slot.box){
            saved_lever.from_pause=true;
            menu_slot.until=~ULONGLONG{0}; // no physics time elapses in the menu
        }
    }else if(saved_lever.from_pause){
        saved_lever.until=GetTickCount64()+250;
        menu_slot.until=saved_lever.until;
    }
    if(t56 && h_mode)log("Road Trip Shift: H %s slot=%d gear=%d device=%d box=%d",
        stop?"pause":"resume",saved_lever.gear,engine_gear==INT_MIN?-2:engine_gear,
        int(power_device_active.load()),int(menu_slot.box!=0));
    paused=stop;
    if(stop)rts_visual::reset();
    leave_drive(true);reload_bindings=true;
    if(!paused)prime_lever();
}
static void SCSAPIFUNC frame_start(scs_event_t,const void *info,scs_context_t) {
    auto start=static_cast<const scs_telemetry_frame_start_t*>(info);
    if(start && (start->flags&SCS_TELEMETRY_FRAME_START_FLAG_timer_restart)){
        leave_drive(saved_lever.from_pause);
        if(saved_lever.owner)prime_lever();
    }
    cruise_inputs={};
    speed_valid=brake_sample=false;clutch_input=clutch_effective=-1;
    engine_gear=INT_MIN;engine_rpm=-1;pedals={};
    if(start)pedals.sim_us=start->paused_simulation_time;
}
static void SCSAPIFUNC sample(scs_string_t,scs_u32_t,const scs_value_t *v,scs_context_t context) {
    // Do not mix a partial set of new readings with last frame's hint.
    // The full sample is evaluated again at the end of this frame.
    cruise.hint=0;
    if((intptr_t)context==14 || (intptr_t)context==15){
        if((intptr_t)context==14 && v && v->type==SCS_VALUE_TYPE_bool)
            cruise_inputs.motor=v->value_bool.value!=0;
        if((intptr_t)context==15 && v && v->type==SCS_VALUE_TYPE_u32)
            cruise_inputs.retarder=v->value_u32.value!=0;
        return;
    }
    if((intptr_t)context==11){
        if(v && v->type==SCS_VALUE_TYPE_fvector && std::isfinite(v->value_fvector.z))
            pedals.accel_z=v->value_fvector.z;
        return;
    }
    if((intptr_t)context==4){
        engine_gear=(v && v->type==SCS_VALUE_TYPE_s32)?v->value_s32.value:INT_MIN;
        return;
    }
    if((intptr_t)context>=8 && (intptr_t)context<=10){
        if((intptr_t)context==8)pedals.running=-1;
        if(v && v->type==SCS_VALUE_TYPE_bool){
            auto &flag=(intptr_t)context==8?pedals.running:(intptr_t)context==9?pedals.parking:pedals.electric;
            flag=v->value_bool.value!=0;
        }
        return;
    }
    if(!v || v->type!=SCS_VALUE_TYPE_float || !std::isfinite(v->value_float.value)){
        if((intptr_t)context==5)engine_rpm=-1;
        return;
    }
    float value=v->value_float.value;
    switch((intptr_t)context){
        case 0:speed=value;speed_valid=true;break;
        case 12:cruise_inputs.target=value;break;
        case 13:if(value>=0 && value<=1)cruise_inputs.effective_brake=value;break;
        case 5:engine_rpm=value;break;
        case 1:brake=value;brake_sample=value>=0 && value<=1;
            if(brake_sample)pedals.brake=int(value*100+.5f);
            break;
        case 6:case 7:
            if(value>=0 && value<=1)
                ((intptr_t)context==6?pedals.throttle:pedals.effective)=int(value*100+.5f);
            break;
        case 2:case 3:
            if(value>=0 && value<=1)
                ((intptr_t)context==2?clutch_input:clutch_effective)=int(value*100+0.5f);
            break;
    }
}
static bool manual_shift_held(){
    return keyboard_action_held(gears.up) || keyboard_action_held(gears.down) ||
        keyboard_action_held(gears.neutral) || keyboard_action_held(gears.higher) ||
        keyboard_action_held(gears.lower) || keyboard_action_held(gears.mode) ||
        keyboard_action_held(gears.program);
}
static bool update_cruise(ULONGLONG now,bool gas,bool stop_key){
    const bool automatic=shifter==Shifter::Automatic && !h_mode;
    const auto &c=cruise_inputs;
    const bool running=automatic && pedals.running==1 && speed_valid && engine_rpm>0 &&
                       !gas && pedals.throttle==0;
    const bool measured=drivetrain.idle>0;
    drivetrain.observe_idle(now,engine_rpm,running && std::fabs(speed)<.05f && pedals.effective==0 &&
                            (engine_gear==0 || clutch_effective>=98));
    if(!measured && drivetrain.idle>0)log("Road Trip Shift: automatic idle measured %.0f rpm",drivetrain.idle);
    const bool allow=running && c.target>0 && patched && selected_valid && power_device_registered &&
        power_device_active && brake_sample && brake==0 && !stop_key && c.effective_brake==0 &&
        pedals.parking==0 && (!motor_registered || c.motor==0) &&
        (!retarder_registered || c.retarder==0) && clutch_input==0 && !manual_shift_held();
    const roadtrip::CruiseSample s{speed,c.target,selected,engine_rpm,engine_gear,pedals.effective,clutch_effective};
    const auto previous=cruise.owned;
    const bool hints=hints_available && gears.higher.semantic && gears.lower.semantic &&
                     keyboard_binding.valid && brake_binding.valid;
    const bool active=cruise.update(now,s,drivetrain,allow,hints);
    if(cruise.owned && cruise.owned!=previous)
        log("Road Trip Shift: cruise upshift observed %d -> %d",cruise.tried,cruise.owned);
    return active;
}
static void update_outputs(ULONGLONG now) {
    const bool stop_key=keyboard_action_held(brake_binding);
    const bool reliable=brake_binding.valid && brake_sample;
    const bool boost=controls.brake.update(now,stop_key,reliable && boost_enabled && brake_hook_ready,interval);
    auto owner=boost && brake>0?player_brake_owner():0;
    const auto previous=brake_actor.load();
    if(previous && previous!=owner){controls.brake={};owner=0;}
    if(previous!=owner)brake_actor=owner;

    const bool held=down(kick_key);
    const bool gas=keyboard_action_held(keyboard_binding);
    const bool ready=patched && selected_valid && power_device_registered && power_device_active &&
                     reliable && brake==0 && !stop_key && !conflict(kick_key);
    const bool power=controls.kickdown(shifter==Shifter::Automatic,held,gas,ready);
    const bool clutch_down=down(clutch_key);
    const bool candidate=h_mode && shifter==Shifter::Manual && t56 && h_hook_ready &&
        clutch_key && power_device_registered && power_device_active &&
        !conflict(clutch_key) && !lever_key(clutch_key);
    auto actor=candidate?player_brake_owner():0;
    if(actor && !t56_actor)t56_actor=actor;
    const bool eligible=actor && actor==t56_actor && actor==h_available.load();
    if(saved_lever.owner && !paused){
        if(!menu_slot.box || now>=saved_lever.until ||
           (!saved_lever.from_pause && (power_device_active ||
               (engine_gear!=INT_MIN && engine_gear!=saved_lever.gear))) ||
           (power_device_active && (!candidate || (actor && actor!=saved_lever.owner)))){
            log("Road Trip Shift: H cancel slot=%d gear=%d device=%d eligible=%d box=%d",saved_lever.gear,
                engine_gear==INT_MIN?-2:engine_gear,int(power_device_active.load()),int(eligible),int(menu_slot.box!=0));
            release_h();forget_lever();
        }else if(saved_lever.from_pause && eligible && engine_gear!=INT_MIN){
            // A telemetry sample alone cannot prove that the returning H
            // handler is still the same box. Keep the identity check until
            // the first successful native poll, even if the gear matches.
            const bool conflict=engine_gear && engine_gear!=saved_lever.gear;
            if(conflict || h_applied){
                if(conflict)release_h();
                else {lever.gear=saved_lever.gear;lever.engaged=true;}
                log("Road Trip Shift: H %s slot=%d gear=%d",conflict?"cancel":"return",
                    saved_lever.gear,engine_gear);
                forget_lever();
            }else prime_lever();
        }
    }
    const bool clutch=controls.clutch(eligible,clutch_down,eligible);
    if(!eligible){if(h_mode)release_h();}
    else {
        const bool up=keyboard_action_held(gears.up);
        const bool lower=keyboard_action_held(gears.down);
        const bool neutral=keyboard_action_held(gears.neutral);
        const bool shortcut=down(shortcuts.edit) || down(shortcuts.toggle) || down(shortcuts.reload);
        lever.update(now,clutch,up,lower,neutral,speed_valid && std::fabs(speed)<.01f,
                     engine_gear,shortcut || !controls.clutch_armed);
        if(lever.engaged){
            h_trying=lever.trying || (lever.settle && engine_gear==lever.gear);
            h_gear=lever.offer(engine_gear);
            // Expiring a shift must not drop the virtual pedal for one tick.
            h_until=now+250;
            h_owner=actor;
        }
    }
    if(!eligible)controls.release={};
    rts_visual::publish(now,eligible && lever.engaged,engine_gear,lever.gear);
    const int target=eligible?controls.release.update(now,clutch,gas || pedals.throttle>0,
        lever.gear,engine_gear,speed_valid?speed:NAN,
        pedals.running==0 && engine_rpm<600?0.f:engine_rpm,drop_rpm,
        pedals.throttle>=0?pedals.throttle:(gas?50:0)):0;
    const bool start_key=eligible && ignition_available && !matches(start_binding,clutch_key) &&
        keyboard_action_held(start_binding);
    const bool can_start=clutch && speed_valid && std::fabs(speed)<.01f && pedals.running==0 &&
        engine_rpm>=0 && engine_rpm<50 && engine_gear==lever.gear && engine_gear!=0;
    const bool fully_open=h_applied && clutch_input==100 && clutch_effective==100;
    const int ignition_sent=delivered[2]?2:delivered[3]?3:0;
    start_target=controls.ignition.update(now,start_key,lever.gear,can_start,fully_open,pedals.electric,ignition_sent);
    clutch_target=target;
    if(!eligible || target || clutch || !lever.engaged || lever.trying || clutch_effective>0)
        settled_gear=0;
    else if(engine_gear!=INT_MIN)
        settled_gear=engine_gear==lever.gear && clutch_effective==0 ? engine_gear:0;
    const bool adaptive=update_cruise(now,gas,stop_key);
    power_axis_until=(power || target || adaptive)?now+250:0;
    request=power?Power:target?Clutch:adaptive?Cruise:Idle;
    const char *status=!h_mode?"other-mode":!t56?"vehicle-or-ratios":!h_hook_ready?"no-hook":
        !candidate?"key-or-device":!actor?"no-player":t56_actor!=actor?"vehicle-changed":
        !eligible?h_reason.load():!controls.clutch_armed?"release-key":
        lever.trying?(lever.offer(engine_gear)?"matching":"unload"):
        target && !clutch?(controls.release.launch?"launch":controls.release.phase):lever.engaged?"virtual":"ready";
    clutch_report.sample(now,clutch_down,shifter_label,power_device_registered && power_device_active,
                         controls.clutch_armed,clutch,delivered[1],clutch_input,clutch_effective,
                         engine_gear,engine_rpm,speed_valid?std::fabs(speed)*3.6f:-1.f,
                         status,lever.gear,h_applied.load(),h_mode?model_id:"-",target,pedals,
                         lever.event,start_target.load(),ignition_sent,cruise_inputs);
    if(eligible){
        const char *reason=!ignition_available?"no-device":!start_binding.valid?"no-binding":
            !clutch?"released":pedals.running==1?"running":!speed_valid?"no-speed":
            std::fabs(speed)>=.01f?"moving":engine_gear!=lever.gear?"gear-change":
            !engine_gear?"neutral":!fully_open?"pedal":!can_start?"rpm-or-engine":
            pedals.electric<0?"no-power-data":!start_key?"idle":start_target?"requested":
            controls.ignition.gear?"waiting":"complete";
        const int idle=controls.release.launch && controls.release.gear==1?
            int(controls.release.first.idle+.5f):-1;
        launch_report.sample(now,clutch,speed_valid?speed*3.6f:NAN,engine_rpm,
            engine_gear,lever.gear,drop_rpm,idle,controls.release.phase,target,delivered[1],
            clutch_input,clutch_effective,pedals,h_applied.load(),reason,start_target.load(),ignition_sent);
    }else launch_report.cancel();
    bool ok;
    if(launch_report.writer.take(ok) && !ok)log("Road Trip Shift: cannot write launch-check.tsv");
    if(clutch_report.writer.take(ok) && !ok)log("Road Trip Shift: cannot write clutch-check.txt");
}
static void SCSAPIFUNC frame_end(scs_event_t,const void*,scs_context_t) {
    rts_visual::frame(visual_viper && !paused,engine_gear,engine_rpm,pedals.running==1,h_mode);
    DWORD pid=0;const DWORD thread=GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    foreground=pid==GetCurrentProcessId();
    // Compare the final SDK state for this frame, never infer it from key timing.
    const bool switched=last_shifter!=Shifter::Unknown && shifter!=Shifter::Unknown && last_shifter!=shifter;
    last_shifter=shifter;
    if(paused || !foreground){leave_drive(paused && foreground);reload_bindings=true;return;}
    keyboard_layout=GetKeyboardLayout(thread);
    const auto now=GetTickCount64();
    refresh_keys(now);
    if(hide_at && now>=hide_at)hide();
    const bool parked=speed_valid && std::fabs(speed)<0.01f;
    const bool modifier=down(shortcuts.modifier);
    // Keep polling the menu key while editing so another press closes it.
    const bool toggle_menu=edit_key.press(modifier,down(shortcuts.edit));
    if(menu!=Menu::Closed){
        if(toggle_menu || !parked || shown!=hud.manager())leave_drive();
        else if(auto hint=capture())show_settings(hint);
        return;
    }
    if(toggle_key.press(modifier,down(shortcuts.toggle))){
        enabled=!enabled;reset_controls();show(enabled?"Road Trip Shift ON":"Road Trip Shift OFF");
    }
    if(reload_key.press(modifier,down(shortcuts.reload))){load_settings();reload_bindings=true;show_settings("INI");}
    if(toggle_menu){
        if(parked){
            reset_controls();menu=Menu::Home;waiting=true;
            show_settings("Esc");return;
        }
        show_settings("Изменить на стоянке");
    }
    if(!enabled)return;
    if(patched && original_reader && adaptive_var){
        const auto value=original_reader(adaptive_var);
        bool changed=selected_valid && std::fabs(selected-value)>0.00001f;
        selected=value;selected_valid=std::isfinite(value);
        if(changed && !switched)show_program();
    }
    if(switched)show_shifter();
    update_outputs(now);
    check_clutch(now);
}

static void SCSAPIFUNC power_input_activity(scs_u8_t active,scs_context_t) {
    // Deactivation may precede the SDK pause notification. Without that
    // notification a normal disconnect must not restore a previous gear.
    if(!active)remember_lever();
    else if(!saved_lever.from_pause)forget_lever();
    power_device_active=active!=0;delivered[0]=delivered[1]=-1;
    delivered[2]=delivered[3]=0;hint_button=0;reset_controls(true);
    if(active)prime_lever();
}
// Input is polled on the main thread, sometimes before telemetry frame_end.
// An existing Viper H session can forward a real second press immediately.
// Leave release timing, the lever and ignition to the normal telemetry path.
static void poll_clutch_press() {
    if(!controls.clutch_armed || controls.release.held || !h_applied || !down(clutch_key))return;
    if(!enabled || paused || !foreground || menu!=Menu::Closed || !power_device_registered || !power_device_active ||
       !h_mode || shifter!=Shifter::Manual || !t56 || !h_hook_ready || request==Power)return;
    const auto actor=h_owner.load();
    const auto until=h_until.load();
    if(!actor || actor!=t56_actor || actor!=h_available || GetTickCount64()>=until ||
       actor!=player_brake_owner())return;
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    if(pid!=GetCurrentProcessId())return;
    clutch_target=controls.release.press();
    power_axis_until=until;
    request=Clutch;
}
// A button pulse lasts one device frame. Keep the release even if
// pause, focus loss or a change to manual has cancelled the request.
static bool poll_hint(scs_input_event_t *event){
    if(hint_button){
        event->input_index=hint_button;event->value_bool.value=false;
        hint_button=0;return true;
    }
    if(!cruise.hint)return false;
    const auto now=GetTickCount64();
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    if(now<cruise.last || now-cruise.last>=100 || !hints_available || current()!=Cruise ||
       !enabled || paused || shifter!=Shifter::Automatic || h_mode || menu!=Menu::Closed ||
       pid!=GetCurrentProcessId() || !original_reader || !adaptive_var ||
       original_reader(adaptive_var)!=cruise.mode || delivered[0]>0 || delivered[1]>0 ||
       delivered[2] || delivered[3] || keyboard_action_held(keyboard_binding) ||
       keyboard_action_held(brake_binding) || manual_shift_held()){
        cruise={};
        Request state=Cruise;
        request.compare_exchange_strong(state,Idle);
        return false;
    }
    hint_button=cruise.hint>0?4:5;
    event->input_index=hint_button;event->value_bool.value=true;
    log("Road Trip Shift: cruise hint %s from %d target %.1f km/h, floor %.0f rpm",
        cruise.hint>0?"up":"down",cruise.gear,cruise.target*3.6f,2*drivetrain.idle);
    cruise.sent(now);
    return true;
}
static scs_result_t SCSAPIFUNC power_input_event(scs_input_event_t *event,scs_u32_t flags,scs_context_t) {
    if(flags&SCS_INPUT_EVENT_CALLBACK_FLAG_first_after_activation){
        // The separate activity callback may already have reset the device
        // and restored the lever before this first input poll.
        if(!power_device_active || !h_mode || !t56 || !lever.engaged || lever.trying || current()!=Idle)
            power_input_activity(1,nullptr);
    }else if(flags&SCS_INPUT_EVENT_CALLBACK_FLAG_first_in_frame){
        poll_clutch_press();
        if(poll_hint(event))return SCS_RESULT_ok;
    }
    // ATS polls until not_found. Release the old axis before raising the other.
    const auto state=current();
    const int ignition=ignition_available && state==Clutch && h_applied?start_target.load():0;
    const int target[4]={state==Power?100:0,state==Clutch?clutch_target.load():0,
                         ignition==roadtrip::InGearStart::IgnitionOn,ignition==roadtrip::InGearStart::Starter};
    for(bool raise:{false,true}){
        for(int i=0;i<4;++i){
            if((target[i]>0)!=raise || delivered[i]==target[i])continue;
            delivered[i]=target[i];event->input_index=i;
            if(i<2)event->value_float.value=target[i]/100.f;
            else event->value_bool.value=target[i]!=0;
            return SCS_RESULT_ok;
        }
    }
    return SCS_RESULT_not_found;
}
extern "C" __declspec(dllexport) SCSAPI_RESULT scs_input_init(scs_u32_t version,const scs_input_init_params_t *params) {
    if(!params || version!=SCS_INPUT_VERSION_1_00)return SCS_RESULT_unsupported;
    auto api=static_cast<const scs_input_init_params_v100_t*>(params);
    if(!api->common.game_id || strcmp(api->common.game_id,"ats") || !api->register_device)return SCS_RESULT_unsupported;
    static const scs_input_device_input_t axes[]={
        {"aforward","Kickdown",SCS_VALUE_TYPE_float,0},
        {"clutch","Clutch",SCS_VALUE_TYPE_float,0},
        {"ignitionon","Ignition on",SCS_VALUE_TYPE_bool,0},
        {"ignitionstrt","Starter",SCS_VALUE_TYPE_bool,0},
        {"gearuphint","Cruise upshift",SCS_VALUE_TYPE_bool,0},
        {"geardownhint","Cruise downshift",SCS_VALUE_TYPE_bool,0}
    };
    static const scs_input_device_t device={"road_trip_shift","Road Trip Shift",SCS_INPUT_DEVICE_TYPE_semantical,
        6,axes,nullptr,power_input_activity,power_input_event};
    power_input_activity(0,nullptr);
    auto result=api->register_device(&device);
    hints_available=result==SCS_RESULT_ok;
    if(!hints_available){
        static const scs_input_device_t no_hints={"road_trip_shift","Road Trip Shift",SCS_INPUT_DEVICE_TYPE_semantical,
            4,axes,nullptr,power_input_activity,power_input_event};
        result=api->register_device(&no_hints);
    }
    ignition_available=result==SCS_RESULT_ok;
    if(!ignition_available){
        // Keep the original axes available if this SDK rejects either button.
        static const scs_input_device_t pedals_only={"road_trip_shift","Road Trip Shift",SCS_INPUT_DEVICE_TYPE_semantical,
            2,axes,nullptr,power_input_activity,power_input_event};
        result=api->register_device(&pedals_only);
    }
    power_device_registered=result==SCS_RESULT_ok;
    return result;
}
extern "C" __declspec(dllexport) SCSAPI_VOID scs_input_shutdown() {
    hints_available=ignition_available=power_device_registered=false;power_input_activity(0,nullptr);forget_lever();
}
extern "C" __declspec(dllexport) SCSAPI_RESULT scs_telemetry_init(scs_u32_t version,const scs_telemetry_init_params_t *params) {
    if(!params || SCS_GET_MAJOR_VERSION(version)!=1)return SCS_RESULT_unsupported;
    auto api=static_cast<const scs_telemetry_init_params_v100_t*>(params);
    if(!api->common.game_id || strcmp(api->common.game_id,"ats"))return SCS_RESULT_unsupported;
    game_log=api->common.log;
    wchar_t file[MAX_PATH]={};
    auto len=GetModuleFileNameW(module_handle,file,MAX_PATH);
    if(!len || len>=MAX_PATH)return SCS_RESULT_generic_error;
    std::wstring folder(file);
    folder.resize(folder.find_last_of(L'\\')+1);
    folder+=L"road_trip_shift";CreateDirectoryW(folder.c_str(),nullptr);
    ini=folder+L"\\road_trip_shift.ini";
    enabled=GetPrivateProfileIntW(L"plugin",L"enabled",1,ini.c_str())!=0;
    paused=true;last_shifter=shifter=Shifter::Unknown;selected_valid=false;shifter_label="?";check_until=0;
    drivetrain={};cruise_inputs={};
    t56=h_mode=visual_viper=false;t56_actor=0;strcpy(model_id,"?");
    rts_visual::reset();
    load_settings();init_input_paths(ini.c_str());
    auto subscribe=[&](scs_event_t e,scs_telemetry_event_callback_t fn){
        return api->register_for_event(e,fn,nullptr)==SCS_RESULT_ok;
    };
    if(!subscribe(SCS_TELEMETRY_EVENT_configuration,configuration) ||
       !subscribe(SCS_TELEMETRY_EVENT_started,activity) || !subscribe(SCS_TELEMETRY_EVENT_paused,activity) ||
       !subscribe(SCS_TELEMETRY_EVENT_frame_start,frame_start) || !subscribe(SCS_TELEMETRY_EVENT_frame_end,frame_end))
        return SCS_RESULT_generic_error;
    const char *names[]={"truck.speed","truck.input.brake","truck.input.clutch","truck.effective.clutch",
                         "truck.engine.gear","truck.engine.rpm","truck.input.throttle",
                         "truck.effective.throttle","truck.engine.enabled","truck.brake.parking",
                         "truck.electric.enabled","truck.local.acceleration.linear","truck.cruise_control",
        "truck.effective.brake","truck.brake.motor","truck.brake.retarder"};
    for(unsigned i=0;i<sizeof(names)/sizeof(*names);i++){
        auto flags=SCS_TELEMETRY_CHANNEL_FLAG_each_frame|SCS_TELEMETRY_CHANNEL_FLAG_no_value;
        auto type=i==4?SCS_VALUE_TYPE_s32:i==11?SCS_VALUE_TYPE_fvector:i==15?SCS_VALUE_TYPE_u32:
            ((i>=8 && i<=10) || i==14)?SCS_VALUE_TYPE_bool:SCS_VALUE_TYPE_float;
        bool ok=api->register_for_channel(names[i],SCS_U32_NIL,type,flags,sample,(void*)(intptr_t)i)==SCS_RESULT_ok;
        if(!ok)log("Unavailable: %s",names[i]);
        if(i==14)motor_registered=ok;
        if(i==15)retarder_registered=ok;
    }
    if(!clutch_report.open(folder+L"\\clutch-check.txt",VERSION))log("Clutch report worker unavailable");
    if(!launch_report.open(folder+L"\\launch-check.tsv",VERSION))log("Launch report worker unavailable");
    if(!binding_worker.start(binding_source,load_keyboard_binding))log("Cannot read ATS keys");
    hud.initialize((uintptr_t)GetModuleHandleW(nullptr));
    patched=install_hooks();
    if(rts_visual::start(module_handle))log("[T56] Integrated Viper DX11 animation registered");
    else log("[T56] Animation unavailable. Check ReShade Full Add-On and remove old viper_t56.addon64");
    log("Road Trip Shift %s HUD=%d kickdown=%d brake=%d",VERSION,hud.ready,patched,brake_hook_ready);
    return SCS_RESULT_ok;
}
extern "C" __declspec(dllexport) SCSAPI_VOID scs_telemetry_shutdown() {
    rts_visual::reset();
    rts_visual::stop(module_handle);
    paused=true;leave_drive();clutch_report.close();launch_report.close();binding_worker.stop(2000);
    if(!restore())log("Road Trip Shift: hook restore failed");
    thunk_memory.reset();patched=brake_hook_ready=h_hook_ready=false;hud={};game_log=nullptr;
}
BOOL WINAPI DllMain(HINSTANCE module,DWORD event,LPVOID) {
    if(event==DLL_PROCESS_ATTACH){module_handle=module;DisableThreadLibraryCalls(module);}
    return TRUE;
}
// Read-only diagnostic used by the offscreen integration test.
extern "C" __declspec(dllexport) void T56ReadDriveV2(rts_visual::Drive* out) {
    if(out)*out=rts_visual::snapshot();
}

#include <atomic>
#include <cstdio>
#include <cstring>
#include <scssdk_telemetry.h>
#include <amtrucks/scssdk_ats.h>
#include <common/scssdk_telemetry_common_configs.h>
#include <common/scssdk_telemetry_truck_common_channels.h>
#include "lever.hpp"

namespace {
std::atomic<t56::Drive> published{t56::Drive{}};
static_assert(decltype(published)::is_always_lock_free);
scs_log_t logger{};
bool viper{}, driving{}, hMode{}, powered{};
uint16_t rpm{};
int current=t56::off;
unsigned traces=0;

void SCSAPIFUNC on_event(scs_event_t event,const void* info,scs_context_t) {
    if (event==SCS_TELEMETRY_EVENT_configuration) {
        const auto* conf=static_cast<const scs_telemetry_configuration_t*>(info);
        if (!conf || !conf->id) return;
        if (!std::strcmp(conf->id,SCS_TELEMETRY_CONFIG_controls)) {
            hMode=false;
            for(auto* a=conf->attributes;a && a->name;++a) {
                if (std::strcmp(a->name,SCS_TELEMETRY_CONFIG_ATTRIBUTE_shifter_type) || a->value.type!=SCS_VALUE_TYPE_string) continue;
                const auto* name=a->value.value_string.value;
                hMode=name && !std::strcmp(name,SCS_SHIFTER_TYPE_hshifter);
                break;
            }
            return;
        }
        if (std::strcmp(conf->id,SCS_TELEMETRY_CONFIG_truck)) return;
        viper=false;
        current=t56::off;
        rpm=0;powered=false;
        published.store({});
        for (auto* a=conf->attributes;a && a->name;++a) {
            if (std::strcmp(a->name,SCS_TELEMETRY_CONFIG_ATTRIBUTE_id) || a->value.type!=SCS_VALUE_TYPE_string) continue;
            const char* id=a->value.value_string.value;
            viper=id && (!std::strcmp(id,"vehicle.dodge.vipergts_02") || !std::strcmp(id,"dodge.vipergts_02"));
            break;
        }
        logger(SCS_LOG_TYPE_message, viper ? "[T56] Viper GTS 2002 detected" : "[T56] Other or missing car. Graphics disabled");
    } else if (event==SCS_TELEMETRY_EVENT_paused) {
        driving=false;
        published.store({});
    } else if (event==SCS_TELEMETRY_EVENT_started) {
        driving=true;
    } else if (event==SCS_TELEMETRY_EVENT_frame_end) {
        const int gear=driving && viper && t56::usable(current) ? current : t56::off;
        t56::Drive state{};
        if(gear!=t56::off) {
            state.gear=gear;
            state.rpm=powered?rpm:0;
            state.h=hMode;
        }
        const auto previous=published.exchange(state);
        if ((gear!=previous.gear || state.h!=previous.h) && gear!=t56::off && traces<48) {
            char msg[100];
            std::snprintf(msg,sizeof msg,"[T56] Confirmed gear=%d H-mode=%d rpm=%u",gear,int(hMode),unsigned(state.rpm));
            logger(SCS_LOG_TYPE_message,msg);
            ++traces;
        }
    }
}
void SCSAPIFUNC on_gear(scs_string_t,scs_u32_t,const scs_value_t* v,scs_context_t) {
    current=(v && v->type==SCS_VALUE_TYPE_s32) ? v->value_s32.value : t56::off;
}
void SCSAPIFUNC on_rpm(scs_string_t,scs_u32_t,const scs_value_t* v,scs_context_t) {
    const float value=(v && v->type==SCS_VALUE_TYPE_float)?v->value_float.value:0.f;
    rpm=value>=300 && value<=10000 ? uint16_t(value+.5f) : 0;
}
void SCSAPIFUNC on_power(scs_string_t,scs_u32_t,const scs_value_t* v,scs_context_t) {
    powered=v && v->type==SCS_VALUE_TYPE_bool && v->value_bool.value;
}
}

// The ReShade add-on only reads this small value. Never call into the SDK on the rendering thread.
extern "C" __declspec(dllexport) int T56ReadGearV1() { return published.load().gear; }
extern "C" __declspec(dllexport) void T56ReadDriveV2(t56::Drive* out) {
    if(out) *out=published.load();
}

extern "C" __declspec(dllexport) SCSAPI_RESULT scs_telemetry_init(
    const scs_u32_t version,const scs_telemetry_init_params_t* const params) {
    if (version!=SCS_TELEMETRY_VERSION_1_01 && version!=SCS_TELEMETRY_VERSION_1_00)
        return SCS_RESULT_unsupported;
    if (!params) return SCS_RESULT_invalid_parameter;
    const auto* p=static_cast<const scs_telemetry_init_params_v100_t*>(params);
    if (!p->common.game_id || std::strcmp(p->common.game_id,SCS_GAME_ID_ATS)) return SCS_RESULT_unsupported;
    logger=p->common.log;
    current=t56::off;published.store({});
    viper=driving=hMode=powered=false;
    rpm=0;
    traces=0;
    constexpr scs_event_t events[]={SCS_TELEMETRY_EVENT_configuration,SCS_TELEMETRY_EVENT_started,
                                  SCS_TELEMETRY_EVENT_paused,SCS_TELEMETRY_EVENT_frame_end};
    unsigned registered=0;
    for (auto e:events) {
        if(p->register_for_event(e,on_event,nullptr)!=SCS_RESULT_ok) break;
        ++registered;
    }
    const auto flags=SCS_TELEMETRY_CHANNEL_FLAG_each_frame|SCS_TELEMETRY_CHANNEL_FLAG_no_value;
    if (registered!=std::size(events) || p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_gear,
        SCS_U32_NIL,SCS_VALUE_TYPE_s32,flags,on_gear,nullptr)!=SCS_RESULT_ok) {
        while(registered) p->unregister_from_event(events[--registered]);
        logger(SCS_LOG_TYPE_error,"[T56] Could not register SCS gear telemetry");
        return SCS_RESULT_generic_error;
    }
    // Missing engine channels silence the vibration without disabling shifts.
    const auto revs=p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_rpm,SCS_U32_NIL,
                                           SCS_VALUE_TYPE_float,flags,on_rpm,nullptr);
    const auto power=p->register_for_channel(SCS_TELEMETRY_TRUCK_CHANNEL_engine_enabled,SCS_U32_NIL,
                                            SCS_VALUE_TYPE_bool,flags,on_power,nullptr);
    if(revs!=SCS_RESULT_ok || power!=SCS_RESULT_ok)
        logger(SCS_LOG_TYPE_warning,"[T56] Engine telemetry unavailable, vibration off");
    logger(SCS_LOG_TYPE_message,"[T56] Read-only telemetry ready v0.2.0");
    return SCS_RESULT_ok;
}

extern "C" __declspec(dllexport) SCSAPI_VOID scs_telemetry_shutdown() {
    published.store({});
    driving=viper=false;
}

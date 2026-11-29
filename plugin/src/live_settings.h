#pragma once
#include <windows.h>
#include <algorithm>
#include <string>

namespace roadtrip {
struct LiveSettings {
    bool readable=false,analog=true,normal=true,anti_hunt=true;
    bool hud=true,russian=false;
    unsigned double_tap_ms=300,hud_ms=2500;
    unsigned toggle_key=10,reload_key=11;
};

inline LiveSettings read_live_settings(std::wstring &path) {
    LiveSettings settings;
    const wchar_t *file=path.c_str();
    wchar_t section_names[256];
    settings.readable=GetPrivateProfileSectionNamesW(section_names,256,file)>0;
    settings.analog=GetPrivateProfileIntW(L"input",L"analog_kickdown",1,file)!=0;
    settings.double_tap_ms=std::clamp(GetPrivateProfileIntW(L"input",L"double_tap_ms",300,file),100u,700u);
    settings.normal=GetPrivateProfileIntW(L"cruise",L"normal_acceleration",1,file)!=0;
    settings.anti_hunt=GetPrivateProfileIntW(L"cruise",L"anti_hunt",1,file)!=0;
    settings.hud=GetPrivateProfileIntW(L"hud",L"enabled",1,file)!=0;
    settings.hud_ms=std::clamp(GetPrivateProfileIntW(L"hud",L"duration_ms",2500,file),1000u,10000u);
    wchar_t language[16]={};
    GetPrivateProfileStringW(L"hud",L"language",L"auto",language,16,file);
    settings.russian=!_wcsicmp(language,L"ru") ||
        (!_wcsicmp(language,L"auto") && PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_RUSSIAN);
    const unsigned toggle=GetPrivateProfileIntW(L"hotkeys",L"toggle_fkey",10,file);
    const unsigned reload=GetPrivateProfileIntW(L"hotkeys",L"reload_fkey",11,file);
    settings.toggle_key=toggle<=12?toggle:10;
    settings.reload_key=reload<=12?reload:11;
    if(settings.toggle_key==settings.reload_key && settings.reload_key)
        settings.reload_key=settings.toggle_key==11?10:11;
    return settings;
}

// Require a release before accepting a press after focus changes or rebinding.
struct Hotkey {
    bool armed=false;
    bool pressed(bool allowed,bool control,bool key) {
        if(!allowed){armed=false;return false;}
        if(!key){armed=true;return false;}
        const bool accept=armed && control;
        armed=false;
        return accept;
    }
};
}

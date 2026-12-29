#pragma once
#include "binding_worker.h"
static roadtrip::BindingSource binding_source;
static roadtrip::BindingWorker binding_worker;
static roadtrip::GearBindings gears;
static HKL keyboard_layout;
static roadtrip::BindingLoad profile_bindings(const std::string &text){
    roadtrip::BindingLoad result;
    result.binding=roadtrip::parse_keyboard_binding(text);
    result.brake_binding=roadtrip::parse_keyboard_binding(text,"dbackward");
    result.start_binding=roadtrip::parse_start_binding(text);
    auto &g=result.gears;
    g.up=roadtrip::parse_keyboard_binding(text,"gearup");
    g.down=roadtrip::parse_keyboard_binding(text,"geardown");
    g.neutral=roadtrip::parse_keyboard_binding(text,"gear0");
    g.higher=roadtrip::parse_keyboard_binding(text,"gearuphint");
    g.lower=roadtrip::parse_keyboard_binding(text,"geardownhint");
    g.mode=roadtrip::parse_keyboard_binding(text,"transemi");
    g.program=roadtrip::parse_keyboard_binding(text,"tranpwrmode");
    result.file_read=!text.empty();
    return result;
}
static bool reload_bindings=true;
static ULONGLONG last_binding_check=0;
static std::string read_input_file(const std::wstring &path) {
    FILE *file=_wfopen(path.c_str(),L"rb");if(!file)return {};
    constexpr long limit=256*1024;
    if(fseek(file,0,SEEK_END)){fclose(file);return {};}
    long size=ftell(file);if(size<0 || size>limit || fseek(file,0,SEEK_SET)){fclose(file);return {};}
    std::string text(size,'\0');size_t read=fread(text.data(),1,text.size(),file);fclose(file);text.resize(read);return text;
}
// Read only the appended bytes. Unverified profiles cannot supply keys.
static bool follow_game_log(roadtrip::BindingSource &source) {
    FILE *file=_wfopen((source.game_home+L"\\game.log.txt").c_str(),L"rb");if(!file)return false;
    std::string chunk(64*1024,'\0');size_t n=fread(chunk.data(),1,64,file);
    long long size=_fseeki64(file,0,SEEK_END)?-1:_ftelli64(file);
    auto &profile_log=source.profile_log;
    if(size>=0) {
        profile_log.begin(chunk.substr(0,n),(uint64_t)size);
        if(!_fseeki64(file,(long long)profile_log.offset,SEEK_SET))
            while(profile_log.offset<(uint64_t)size && (n=fread(chunk.data(),1,chunk.size(),file))>0)profile_log.feed(chunk.data(),n);
    }
    // ATS can append more bytes between the size check and the last read.
    const bool ok=!ferror(file) && size>0 && profile_log.offset>=(uint64_t)size;
    fclose(file);
    return ok;
}
static void init_input_paths(const wchar_t *ini) {
    wchar_t value[MAX_PATH]={};GetPrivateProfileStringW(L"input",L"controls_file",L"",value,MAX_PATH,ini);
    binding_source={};binding_source.controls_override=value;
    auto &game_home=binding_source.game_home;
    wchar_t documents[MAX_PATH]={};
    if(SUCCEEDED(SHGetFolderPathW(nullptr,CSIDL_PERSONAL,nullptr,SHGFP_TYPE_CURRENT,documents)))
        game_home=std::wstring(documents)+L"\\American Truck Simulator";
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argv) {
        for(int i=1;i+1<argc;++i)if(!wcscmp(argv[i],L"-homedir")) {
            // The game keeps its data in "American Truck Simulator" inside -homedir, as under Documents.
            wchar_t full[MAX_PATH]={};DWORD n=GetFullPathNameW(argv[i+1],MAX_PATH,full,nullptr);
            game_home=n && n<MAX_PATH?full:L"";
            while(!game_home.empty() && (game_home.back()==L'\\' || game_home.back()==L'/'))game_home.pop_back();
            if(!game_home.empty())game_home+=L"\\American Truck Simulator";
            break;
        }
        LocalFree(argv);
    }
    keyboard_binding={};brake_binding={};start_binding={};gears={};reload_bindings=true;last_binding_check=0;
}
// Worker thread: file I/O and parsing only.
// Results are consumed by the game thread.
static roadtrip::BindingLoad load_keyboard_binding(roadtrip::BindingSource &source) {
    std::wstring path;
    if(!source.controls_override.empty()) {
        bool absolute=source.controls_override.size()>1 && source.controls_override[1]==L':';
        path=absolute?source.controls_override:source.game_home+L"\\"+source.controls_override;
    } else if(!source.game_home.empty()) {
        if(!follow_game_log(source))return {};
        const auto &profile=source.profile_log.profile;
        if(!profile.id.empty())path=source.game_home+(profile.steam?L"\\steam_profiles\\":L"\\profiles\\")+
            std::wstring(profile.id.begin(),profile.id.end())+L"\\controls.sii";
    }
    return profile_bindings(read_input_file(path));
}
// A scan depends on the active layout, not on this frame. Keep extended
// scans in the second bank so left and right modifiers remain distinct.
static unsigned mapped_key(unsigned scan){
    static HKL previous;
    static unsigned char keys[512]{};
    if(previous!=keyboard_layout){
        previous=keyboard_layout;
        std::fill_n(keys,512,0);
    }
    const unsigned index=(scan&255u)+((scan>>8)==0xe0?256u:0u);
    if(!keys[index]){
        const auto key=MapVirtualKeyExW(scan,MAPVK_VSC_TO_VK_EX,keyboard_layout);
        if(key<255)keys[index]=static_cast<unsigned char>(key);
    }
    return keys[index];
}
static bool keyboard_action_held(const roadtrip::KeyboardBinding &binding) {
    if(!foreground || !binding.valid)return false;
    for(unsigned scan:binding.scans) {
        UINT key=mapped_key(scan);
        if(key && (GetAsyncKeyState(key)&0x8000))return true;
    }
    return false;
}
static bool down(unsigned vk){return vk && vk<255 && (GetAsyncKeyState(vk)&0x8000);}
static bool matches(const roadtrip::KeyboardBinding &binding,unsigned vk) {
    if(!binding.valid || !vk)return false;
    for(auto scan:binding.scans)
        if(mapped_key(scan)==vk)return true;
    return false;
}
static std::string label(unsigned vk) {
    if(!vk)return "-";
    if(vk==VK_LMENU)return "Left Alt";
    if(vk==VK_RMENU)return "Right Alt";
    wchar_t name[64]={};
    unsigned code=MapVirtualKeyW(vk,MAPVK_VK_TO_VSC_EX);
    if(!GetKeyNameTextW(((code&255)<<16)|(code>255?1<<24:0),name,64))return "VK"+std::to_string(vk);
    char out[256]={};WideCharToMultiByte(CP_UTF8,0,name,-1,out,sizeof out,nullptr,nullptr);
    return out;
}

#include "IPluginInterface.h"
#include "Glacier/ZItem.h"
#include "Glacier/Pins.h"
#include "Glacier/ZGameLoopManager.h"
#include "Glacier/ZGameTime.h"
#include "Globals.h"
#include "EffectCodec.h"
#include <bcrypt.h>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <mutex>
#include <sstream>
#include <vector>

namespace {
constexpr uintptr_t padTableRva = 0x30da950; // four int32 game-owned Sony pad handles
constexpr uintptr_t profileOffset = 0x1cd;
constexpr auto exeHash = "2856380e426639af0f3326140cc8081cd08b943ffab002fed2f5aef0fdf24f8f";
constexpr auto sdkHash = "806d67f3f6d5cd642f2ce96f4980f9a0dcce098b5b6b360e24e80a7bd1fba4a6";
constexpr auto dllHash = "9fef0708ce651b6d54cdf382a954351c69b8902d3b6c2dedce57ad4d48db9727";

template<class T> bool readMemory(uintptr_t address, T& result) {
    SIZE_T n = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address),
        &result,sizeof(result),&n) && n==sizeof(result);
}
std::filesystem::path modulePath(HMODULE module) {
    std::array<wchar_t,32768> path{};
    auto n=GetModuleFileNameW(module,path.data(),static_cast<DWORD>(path.size()));
    if (!n || n>=path.size()) return {};
    return std::filesystem::path(path.data());
}
std::string sha256(const std::filesystem::path& path) {
    if (path.empty()) return {};
    std::ifstream f(path,std::ios::binary);
    if (!f) return {};
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    BCRYPT_HASH_HANDLE hash=nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0) return {};
    DWORD len=0,got=0;
    std::string result;
    if (BCryptGetProperty(algorithm,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&len),sizeof(len),&got,0)>=0 && len) {
        std::vector<UCHAR> object(len);
        if (BCryptCreateHash(algorithm,&hash,object.data(),len,nullptr,0,0)>=0) {
            std::vector<UCHAR> chunk(65536);
            bool ok=true;
            while(f) {
                f.read(reinterpret_cast<char*>(chunk.data()),chunk.size());
                if (f.gcount() && BCryptHashData(hash,chunk.data(),static_cast<ULONG>(f.gcount()),0)<0) {
                    ok=false; break;
                }
            }
            std::array<UCHAR,32> digest{};
            if (ok && f.eof() && BCryptFinishHash(hash,digest.data(),static_cast<ULONG>(digest.size()),0)>=0) {
                std::ostringstream s;
                for(auto x:digest) s<<std::hex<<std::setfill('0')<<std::setw(2)<<static_cast<unsigned>(x);
                result=s.str();
            }
            BCryptDestroyHash(hash);
        }
    }
    BCryptCloseAlgorithmProvider(algorithm,0);
    return result;
}
bool foreground() {
    DWORD pid=0;
    GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
std::string hex(int x) {
    std::ostringstream s; s << "0x" << std::hex << static_cast<uint32_t>(x);
    return s.str();
}
}

class HitmanNativeTriggerBridge : public IPluginInterface {
    using PadBuffer = int(__cdecl*)(int,void*);
public:
    void OnEngineInitialized() override {
        if (started_) return;
        started_=true;
        std::array<wchar_t,MAX_PATH+1> temp{};
        auto n=GetTempPathW(static_cast<DWORD>(temp.size()),temp.data());
        if (!n || n>=temp.size()) return;
        log_.open(std::filesystem::path(temp.data()) / L"HitmanNativeTriggerBridge.txt",std::ios::trunc);
        if (!log_) return;
        start_=GetTickCount64();
        Log("BEGIN v0.3; original data, reconstructed drawn-weapon timing incl hip-fire; no gameplay writes");
        gameBase_=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        HMODULE sony=GetModuleHandleW(L"libScePad.dll");
        HMODULE sdk=GetModuleHandleW(L"ZHMModSDK.dll");
        if (!sony || !sdk || sha256(modulePath(nullptr))!=exeHash ||
            sha256(modulePath(sony))!=dllHash || sha256(modulePath(sdk))!=sdkHash) {
            Log("STOP executable, Sony DLL or SDK SHA256 differs from analysed build"); return;
        }
        set_=reinterpret_cast<PadBuffer>(GetProcAddress(sony,"scePadSetTriggerEffect"));
        bus_=reinterpret_cast<PadBuffer>(GetProcAddress(sony,"scePadGetControllerBusType"));
        state_=reinterpret_cast<PadBuffer>(GetProcAddress(sony,"scePadGetTriggerEffectState"));
        type_=reinterpret_cast<PadBuffer>(GetProcAddress(sony,"scePadGetControllerType"));
        read_=reinterpret_cast<PadBuffer>(GetProcAddress(sony,"scePadReadState"));
        if (!set_ || !bus_ || !state_ || !type_ || !read_ || !Globals::GameLoopManager ||
            !Hooks::ZUpdateEventContainer_AddDelegate || !Hooks::ZUpdateEventContainer_RemoveDelegate ||
            !Hooks::SignalOutputPin || !Hooks::ZHM5ItemWeapon_FireProjectiles ||
            !Hooks::ZEntitySceneContext_ClearScene || !Hooks::ZApplicationEngineWin32_OnMainWindowActivated) {
            Log("STOP native API or required SDK interfaces missing"); return;
        }
        Hooks::SignalOutputPin->AddDetour(this,&OnOutput);
        Hooks::ZHM5ItemWeapon_FireProjectiles->AddDetour(this,&OnFire);
        Hooks::ZEntitySceneContext_ClearScene->AddDetour(this,&OnClear);
        Hooks::ZApplicationEngineWin32_OnMainWindowActivated->AddDetour(this,&OnFocus);
        if (Hooks::ZHM5ItemWeapon_SetBulletsInMagazine)
            Hooks::ZHM5ItemWeapon_SetBulletsInMagazine->AddDetour(this,&OnAmmo);
        else Log("NOTE: magazine setter hook unavailable; ammo updated on live equip/fire only");
        activeHooks_=true;
        Globals::GameLoopManager->RegisterFrameUpdate(
            ZMemberDelegate<HitmanNativeTriggerBridge,void(const SGameUpdateEvent&)>(this,&HitmanNativeTriggerBridge::Tick),
            1,EUpdateMode::eUpdateAlways);
        frameRegistered_=true;
        Log("READY: owner-verified drawn weapon event cache; L2 not required; Ctrl+F10 disables until restart");
    }
    ~HitmanNativeTriggerBridge() override {
        if (frameRegistered_ && Globals::GameLoopManager)
            Globals::GameLoopManager->UnregisterFrameUpdate(
                ZMemberDelegate<HitmanNativeTriggerBridge,void(const SGameUpdateEvent&)>(this,&HitmanNativeTriggerBridge::Tick),
                1,EUpdateMode::eUpdateAlways);
        if (activeHooks_) {
            Hooks::SignalOutputPin->RemoveDetoursWithContext(this);
            Hooks::ZHM5ItemWeapon_FireProjectiles->RemoveDetoursWithContext(this);
            Hooks::ZEntitySceneContext_ClearScene->RemoveDetoursWithContext(this);
            Hooks::ZApplicationEngineWin32_OnMainWindowActivated->RemoveDetoursWithContext(this);
            if (Hooks::ZHM5ItemWeapon_SetBulletsInMagazine)
                Hooks::ZHM5ItemWeapon_SetBulletsInMagazine->RemoveDetoursWithContext(this);
        }
        std::lock_guard lock(mutex_);
        Reset("unload");
    }

private:
    std::recursive_mutex mutex_;
    std::ofstream log_;
    uint64_t start_=0, nextTick_=0;
    size_t logLines_=0;
    bool started_=false, activeHooks_=false, frameRegistered_=false, disabled_=false;
    uintptr_t gameBase_=0;
    PadBuffer set_=nullptr,bus_=nullptr,state_=nullptr,type_=nullptr,read_=nullptr;
    int activeHandle_=-1, magazine_=-1;
    bool aiming_=false, haveProfile_=false, hasEffect_=false;
    bool pausePin_=false, windowActive_=true;
    bool controllerWarned_=false, profileWarned_=false, cacheWarned_=false;
    std::string lastPadStatus_;
    int lastLeft_=-1;
    ZEntityImpl* trackedRoot_=nullptr;
    ZEntityImpl* trackedOwner_=nullptr;
    IFirearm* trackedFirearm_=nullptr; // opaque identity only; never dereferenced outside a live gameplay event
    bridge::Config config_{};
    bridge::Bytes lastCommand_=bridge::reset();

    void Log(const std::string& s) {
        if (log_ && logLines_++<10000) {
            log_ << GetTickCount64()-start_ << " ms " << s << '\n';
            log_.flush();
        }
    }

    // No controller initialization/open/close: reuse only Hitman's own handles.
    bool Handles(std::array<int,4>& a) {
        return readMemory(gameBase_+padTableRva,a);
    }
    bool StillOwned(int h) {
        std::array<int,4> a{};
        if (!Handles(a) || h<=0) return false;
        for(auto x:a) if (x==h) return true;
        return false;
    }
    void Reset(const char* why) {
        if (!hasEffect_) return;
        if (set_ && StillOwned(activeHandle_)) {
            auto off=bridge::reset();
            int rc=set_(activeHandle_,off.data());
            Log(std::string("RESET ")+why+" rc="+hex(rc));
            if (rc!=0) {
                Log("RESET FAILED: unplug controller if resistance persists; bridge disabled");
                disabled_=true;
            }
        } else {
            Log(std::string("RESET skipped: game handle vanished; unplug if resistance persists: ")+why);
            disabled_=true;
        }
        hasEffect_=false;
        activeHandle_=-1;
        lastCommand_=bridge::reset();
    }
    void Clear(const char* why) {
        if(trackedRoot_ || haveProfile_) Log(std::string("CLEAR ")+why);
        Reset(why); aiming_=false; trackedRoot_=nullptr; trackedOwner_=nullptr; trackedFirearm_=nullptr;
        haveProfile_=false; magazine_=-1; cacheWarned_=false; lastLeft_=-1;
    }

    bool ReadProfile(ZHM5ItemWeapon* weapon, IFirearm* firearm) {
        if (disabled_ || !weapon || !firearm || !SDK()) return false;
        auto player=SDK()->GetLocalPlayer();
        if (!player || weapon->m_pOwner!=player.m_entityRef) return false;
        auto address=reinterpret_cast<uintptr_t>(&firearm->GetWeaponConfig());
        bridge::Config c{};
        if (!address || !readMemory(address+profileOffset,c)) return false;
        bool changed=(!haveProfile_ || c!=config_ || trackedFirearm_!=firearm);
        if (trackedRoot_!=static_cast<ZEntityImpl*>(weapon)) Reset("weapon changed");
        trackedRoot_=static_cast<ZEntityImpl*>(weapon);
        trackedOwner_=player.m_entityRef.GetEntity();
        trackedFirearm_=firearm;
        config_=c; haveProfile_=true;
        int before=magazine_;
        magazine_=firearm->GetBulletsInMagazine();
        if(!changed && before!=magazine_) Log("AMMO observed="+std::to_string(magazine_));
        cacheWarned_=false;
        if (changed) {
            std::ostringstream s; s<<"PROFILE owner verified bytes=";
            for(auto i:c) s<<static_cast<unsigned>(i)<<',';
            s<<" magazine="<<magazine_;
            Log(s.str()); profileWarned_=false;
        }
        return true;
    }

    bool ReadEntity(ZEntityRef entity) {
        // For the logged player equip pin, GetEntity() equalled the weapon pointer.
        // Require the independently resolved IFirearm interface to match the SDK layout.
        auto* root=entity.GetEntity();
        if (!root) return false;
        auto* firearm=entity.QueryInterface<IFirearm>();
        if (!firearm) return false;
        auto* weapon=reinterpret_cast<ZHM5ItemWeapon*>(root);
        if (static_cast<IFirearm*>(weapon)!=firearm) return false;
        return ReadProfile(weapon,firearm);
    }

    // Reuse the original game's existing handles; collect rejection details.
    bool SelectPad(int& chosen, bool& leftPressed) {
        std::array<int,4> a{};
        chosen=-1; leftPressed=false;
        if (!Handles(a)) {
            if(lastPadStatus_!="PAD table unreadable") {
                lastPadStatus_="PAD table unreadable"; Log(lastPadStatus_);
            }
            return false;
        }
        std::ostringstream detail;
        detail<<"PAD table=";
        for(auto h:a) detail<<hex(h)<<',';
        bool ambiguous=false;
        for(int h:a) {
            if(h<=0 || h==chosen) continue;
            std::array<uint8_t,512> buf{};
            int rc=bus_(h,buf.data());
            detail<<" ["<<hex(h)<<" bus_rc="<<hex(rc)<<" bus="<<unsigned(buf[0]);
            if(rc!=0 || buf[0]!=1 || buf[1] || buf[2] || buf[3]) {detail<<']'; continue;}
            buf.fill(0);
            rc=type_(h,buf.data());
            detail<<" type_rc="<<hex(rc)<<" type="<<unsigned(buf[0]);
            if(rc!=0 || buf[0]!=2 || buf[1] || buf[2] || buf[3]) {detail<<']'; continue;}
            buf.fill(0);
            rc=state_(h,buf.data());
            detail<<" state_rc="<<hex(rc);
            if(rc!=0) {detail<<']'; continue;}
            buf.fill(0);
            rc=read_(h,buf.data());
            detail<<" read_rc="<<hex(rc)<<" connected="<<unsigned(buf[0x4c])<<']';
            if(rc!=0 || !buf[0x4c]) continue;
            if(chosen>0) {ambiguous=true; break;}
            chosen=h; leftPressed=buf[8]!=0;
        }
        detail<<" selected="<<(ambiguous?"ambiguous":hex(chosen));
        if(detail.str()!=lastPadStatus_) {lastPadStatus_=detail.str(); Log(lastPadStatus_);}
        if(!ambiguous && chosen>0 && int(leftPressed)!=lastLeft_) {
            lastLeft_=int(leftPressed);
            Log(std::string("L2 physical observation ")+(leftPressed?"pressed":"released"));
        }
        return !ambiguous && chosen>0;
    }

    void Tick(const SGameUpdateEvent&) {
        std::lock_guard lock(mutex_);
        try {
            auto now=GetTickCount64();
            if(foreground() && (GetAsyncKeyState(VK_CONTROL)&0x8000) &&
                (GetAsyncKeyState(VK_F10)&0x8000)) {
                disabled_=true; Clear("manual emergency disable"); return;
            }
            if (disabled_ || !windowActive_ || !foreground() || pausePin_ || !Globals::GameTimeManager || Globals::GameTimeManager->m_bPaused) {
                Reset("disabled/focus/pause"); aiming_=false; return;
            }
            if(!trackedRoot_) { Reset("no drawn firearm"); return; }
            if(now<nextTick_) return;
            nextTick_=now+50;
            auto player=SDK()->GetLocalPlayer();
            if (!player || (trackedOwner_ && player.m_entityRef.GetEntity()!=trackedOwner_)) {
                Clear("player unavailable/changed"); return;
            }
            // The previous log proved player-owned weapons are not present in the
            // queried world-inventory array. Use only copied values from owner-checked
            // equip/fire events, and match later magazine events by opaque identity.
            // No stored weapon pointer is ever dereferenced in this frame callback.
            if (!haveProfile_ || !trackedFirearm_ || !trackedOwner_ || magazine_<0) {
                Reset("no owner-verified event snapshot");
                if(!cacheWarned_) {Log("WAIT: no locally owned weapon profile snapshot"); cacheWarned_=true;}
                return;
            }
            int handle=-1; bool left=false;
            if (!SelectPad(handle,left)) {
                Reset("USB pad unavailable or ambiguous");
                if(!controllerWarned_) { Log("WAIT: no unique connected USB Sony handle"); controllerWarned_=true; }
                return;
            }
            controllerWarned_=false;
            if(hasEffect_ && handle!=activeHandle_) Reset("controller changed");
            if(disabled_) return;
            bridge::Bytes cmd{};
            if(!bridge::command(config_, magazine_==0,cmd)) {
                Reset("unsupported original profile");
                if(!profileWarned_) {Log("SKIP: native mode or parameter outside verified range, no clamping"); profileWarned_=true;}
                return;
            }
            if(cmd==bridge::reset()) {Reset("original off profile"); return;}
            if(hasEffect_ && activeHandle_==handle && cmd==lastCommand_) return;
            // Mark attempted before the call; on error try an explicit reset, then disable.
            activeHandle_=handle; hasEffect_=true;
            int rc=set_(handle,cmd.data());
            Log(std::string("SET ")+(magazine_==0?"empty":"loaded")+" handle="+hex(handle)+
                " leftMode="+std::to_string(cmd[8])+" rightMode="+std::to_string(cmd[64])+
                " r2data="+std::to_string(cmd[72])+","+std::to_string(cmd[73])+","+
                std::to_string(cmd[74])+" L2="+(left?"pressed":"released")+
                " aim_pin="+(aiming_?"on":"off")+" rc="+hex(rc));
            if(rc!=0) { Reset("setter error"); disabled_=true; Log("STOP setter rejected effect"); return; }
            lastCommand_=cmd;
            std::array<uint8_t,512> feedback{};
            int stateRc=state_(handle,feedback.data());
            uint32_t leftState=0,rightState=0;
            std::memcpy(&leftState,feedback.data(),4);
            std::memcpy(&rightState,feedback.data()+4,4);
            Log("POST SET query rc="+hex(stateRc)+" raw="+hex(static_cast<int>(leftState))+","+hex(static_cast<int>(rightState)));
        } catch(...) {disabled_=true; Reset("exception");}
    }

    void Pin(ZEntityRef e,uint32_t id) {
        std::lock_guard lock(mutex_);
        if(disabled_) return;
        switch(static_cast<ZHMPin>(id)) {
        case ZHMPin::WeaponPlayerEquipped:
            Clear("equip");
            trackedRoot_=e.GetEntity(); // candidate identity; validated in a live equip/fire event
            if(!ReadEntity(e)) Log("EQUIP candidate; waiting for a locally owned weapon event");
            else Log("DRAW verified by WeaponPlayerEquipped");
            break;
        case ZHMPin::WeaponPlayerUnEquipped:
            Clear("WeaponPlayerUnEquipped"); break;
        case ZHMPin::HM_WeaponUnequipped:
            Clear("HM_WeaponUnequipped"); break;
        case ZHMPin::HM_WeaponSwapped:
            Clear("HM_WeaponSwapped"); break;
        case ZHMPin::OnHolster:
            Clear("OnHolster"); break;
        case ZHMPin::WeaponStartReload:
        case ZHMPin::WeaponReload:
        case ZHMPin::WeaponFireEmpty:
            if(e.GetEntity()==trackedRoot_ && trackedRoot_) {
                if(ReadEntity(e)) Log("AMMO live reload/empty event="+std::to_string(magazine_));
            }
            break;
        case ZHMPin::HitmanAimBegin:
        case ZHMPin::WeaponAimStart:
            if(!aiming_) Log("AIM start");
            aiming_=true; break;
        case ZHMPin::HitmanAimEnd:
        case ZHMPin::WeaponAimStop:
            if(aiming_) Log("AIM stop");
            // Aiming is telemetry only. Hip fire uses the same weapon profile.
            aiming_=false; break;
        case ZHMPin::OnPause:
            pausePin_=true; aiming_=false; Reset("pause pin"); break;
        case ZHMPin::OnUnpause:
            pausePin_=false; break;
        default: break;
        }
    }
    static HookResult<bool> OnOutput(void* p,Hook<bool(ZEntityRef,uint32_t,const ZObjectRef&)>*,
            ZEntityRef e,uint32_t id,const ZObjectRef&) {
        try { static_cast<HitmanNativeTriggerBridge*>(p)->Pin(e,id); } catch(...) {}
        return HookAction::Continue{};
    }
    static HookResult<bool> OnFire(void* p,Hook<bool(ZHM5ItemWeapon*,bool)>*,ZHM5ItemWeapon* w,bool) {
        try {
            auto* self=static_cast<HitmanNativeTriggerBridge*>(p);
            std::lock_guard lock(self->mutex_);
            if(w) self->ReadProfile(w,static_cast<IFirearm*>(w));
        } catch(...) {}
        return HookAction::Continue{};
    }
    static HookResult<void> OnAmmo(void* p,Hook<void(IFirearm*,int32_t)>*,IFirearm* f,int32_t count) {
        try {
            auto* self=static_cast<HitmanNativeTriggerBridge*>(p);
            std::lock_guard lock(self->mutex_);
            if(f==self->trackedFirearm_ && self->haveProfile_ && count>=0 && count<=65535) {
                // The real setter's requested value is observed before it runs;
                // the next live fire/equip observation supersedes it.
                if(self->magazine_!=count) self->Log("AMMO setter requested="+std::to_string(count));
                self->magazine_=count;
            }
        } catch(...) {}
        return HookAction::Continue{};
    }
    static HookResult<void> OnClear(void* p,Hook<void(ZEntitySceneContext*,bool)>*,ZEntitySceneContext*,bool) {
        try {
            auto* self=static_cast<HitmanNativeTriggerBridge*>(p);
            std::lock_guard lock(self->mutex_); self->Clear("scene clear"); self->pausePin_=false;
        } catch(...) {}
        return HookAction::Continue{};
    }
    static HookResult<void> OnFocus(void* p,Hook<void(ZApplicationEngineWin32*,bool)>*,ZApplicationEngineWin32*,bool on) {
        try {
            auto* self=static_cast<HitmanNativeTriggerBridge*>(p);
            std::lock_guard lock(self->mutex_);
            self->windowActive_=on;
            if(!on) {self->aiming_=false; self->Reset("window inactive");}
        } catch(...) {}
        return HookAction::Continue{};
    }
};
DEFINE_ZHM_PLUGIN(HitmanNativeTriggerBridge)

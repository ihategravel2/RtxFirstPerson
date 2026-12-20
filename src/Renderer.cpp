// Bedrock GDK 1.26.60.05, Windows x64. All addresses are image-relative.
// No external controller, shader replacement or edits to the executable on disk.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winver.h>
#include <safetyhook.hpp>
#include "ReflectionCore.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <vector>
#pragma comment(lib, "version.lib")

namespace rtx {
namespace {
using Address = std::uintptr_t;
using Clock = ULONGLONG;
using Context = safetyhook::Context;
static_assert(sizeof(void*) == 8);

constexpr Address viewer = 0x5390cc8, camera = 0x5390d72, compareBones = 0x6694d5f,
                  gather = 0xbcc0ff0, upload = 0xe82e60c;
Address image{};
wchar_t logFile[MAX_PATH], offFile[MAX_PATH], diagnostics[MAX_PATH];
SRWLOCK lock = SRWLOCK_INIT;
std::atomic_bool running{false};

struct Scene {
    LightingHistory history;
    PoseGuard poses;
    EquipHint hint;
    Clock lastBuild{}, lastKeep{}, hintAt{}, nextPoll{}, nextLog{};
    std::uint64_t builds{}, keepFrame{}, kept{}, changed{}, prepared{}, restored{}, equipHidden{};
    unsigned misses{}, body{}, item{}, hand{}, total{};
    bool third{}, disabled{}, failed{}, verbose{};
    void clearTracking() noexcept {
        history.reset();
        poses.reset();
        lastKeep = hintAt = keepFrame = misses = 0;
        body = item = hand = 0;
    }
} s;

// Optional lab flags live alongside the DLL. The normal path logs startup,
// first match, faults and shutdown only. All callback state is locked.
bool initPaths() noexcept {
    HMODULE mod{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&logFile), &mod)) return false;
    wchar_t dir[MAX_PATH]{};
    const auto n = GetModuleFileNameW(mod, dir, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    auto tail = std::wcsrchr(dir, L'\\');
    if (!tail) return false;
    tail[1] = 0;
    return swprintf_s(logFile,L"%lsreflection.log",dir) > 0 &&
           swprintf_s(offFile,L"%lsdisabled.flag",dir) > 0 &&
           swprintf_s(diagnostics,L"%lsdiagnostics.flag",dir) > 0;
}
void report(const char* reason, bool truncate = false) noexcept {
    char line[768];
    const auto p = s.poses.status();
    const int n = std::snprintf(line, sizeof line,
        "%llu %s | pid=%lu enabled=%d third=%d builds=%llu total=%u retained=%llu changed=%llu "
        "body=%u item=%u hand=%u prepared=%llu restored=%llu equipHidden=%llu "
        "paused=%d ready=%d held=%u heldTotal=%llu misses=%u fault=%d\r\n",
        GetTickCount64(),reason,GetCurrentProcessId(),!s.failed && !s.disabled && running.load(),s.third,
        s.builds,s.total,s.kept,s.changed,s.body,s.item,s.hand,s.prepared,s.restored,
        s.equipHidden,p.paused,p.poseReady,p.held,p.heldTotal,s.misses,s.failed);
    if(n<=0 || n>=static_cast<int>(sizeof line)) return;
    HANDLE h = CreateFileW(logFile,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
                           truncate ? CREATE_ALWAYS : OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(h,line,static_cast<DWORD>(n),&written,nullptr);
        CloseHandle(h);
    }
}
void fail(const char* msg) noexcept {
    if(!s.failed) {
        s.failed = true;
        report(msg);
    }
}

// Check both the version resource and all renderer sites, including neighbors.
// A prior controller or another mod modifying these locations prevents enable.
bool supported() {
    wchar_t file[MAX_PATH]{};
    const auto len = GetModuleFileNameW(nullptr,file,MAX_PATH);
    if(!len || len >= MAX_PATH) return false;
    auto name = std::wcsrchr(file, L'\\');
    if (!name || _wcsicmp(name+1,L"Minecraft.Windows.exe")) return false;
    DWORD unused{}, bytes=GetFileVersionInfoSizeW(file,&unused);
    if(!bytes || bytes>4*1024*1024) return false;
    std::vector<unsigned char> info(bytes);
    VS_FIXEDFILEINFO* vi{};
    UINT size{};
    if(!GetFileVersionInfoW(file,0,bytes,info.data()) ||
       !VerQueryValueW(info.data(),L"\\",reinterpret_cast<void**>(&vi),&size) ||
       size<sizeof(*vi) || vi->dwSignature!=VS_FFI_SIGNATURE ||
       vi->dwFileVersionMS!=MAKELONG(26,1) || vi->dwFileVersionLS!=MAKELONG(5,60)) return false;
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image +
        reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    const auto length = nt->OptionalHeader.SizeOfImage;
    if (length <= 0xf0a8920 || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return false;
    const auto same=[&](Address at, const auto& sig) {
        MEMORY_BASIC_INFORMATION mbi{};
        auto site=reinterpret_cast<void*>(image+at);
        return at+sizeof(sig)-1 <= length && VirtualQuery(site,&mbi,sizeof mbi) &&
               mbi.State==MEM_COMMIT && (mbi.Protect & (PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)) &&
               std::memcmp(site,sig,sizeof(sig)-1)==0;
    };
    return same(0x5390b70,"\x48\x89\xcf") &&
           same(viewer,"\x84\xc0\x0f\x85\xb4\x00\x00\x00") &&
           same(0x5390cfb,"\x4c\x89\xa7\xe0\x01\x00\x00") &&
           same(camera,"\x84\xc0\x75\x0e\x41\xf6\x87\x38\x02\x00\x00\x01\x0f\x85\x31\xff\xff\xff") &&
           same(0x6694d58,"\x4d\x8b\x80\xc8\x00\x00\x00") &&
           same(compareBones,"\x49\x89\xc1\x49\xc1\xe1\x06") &&
           same(0x6694eef,"\x4c\x89\x85\x08\x02\x00\x00") &&
           same(gather,"\x55\x41\x57\x41\x56\x41\x55\x41\x54\x56\x57\x53\x48\x81\xec\x78") &&
           same(upload,"\x66\x0f\x29\x75\xe0") &&
           same(0xe82e71f,"\x48\x8b\x8d\xb0\x16\x00\x00") &&
           same(0xe82e729,"\x48\x8b\x80\x40\x02\x00\x00") &&
           same(0xe82e740,"\x49\x8b\x06");
}

template<typename T = Address> T get(Address base, Address offset=0) noexcept {
    T out;
    std::memcpy(&out,reinterpret_cast<const void*>(base+offset),sizeof out);
    return out;
}
bool paused(Address renderer) noexcept {
    const Address client = get(renderer,0x1160);
    const Address game = client ? get(client,0x1d0) : 0;
    if(!game || get(game)!=image+0xf0a8920) return false;
    const Address timer=get(game,0xe8);
    return timer && get<float>(timer,0x3c)>=0;
}
void onCamera(Context& c, Clock now) noexcept {
    if(now-s.lastBuild>200) return;
    const bool third=(c.rax&0xff)!=0;
    if(third!=s.third) {
        s.third=third;
        s.clearTracking();
        s.nextLog=0;
    }
}
void onViewer(Context& c, Clock now) noexcept {
    if(now-s.lastBuild>200 || (c.rax&0xff) || !c.rsi || !c.rdi || get<std::uint8_t>(c.rsi,0x4c)) return;
    // Only the local first-person removal decision reaches this branch.
    // In some camera transitions it precedes the next onCamera notification.
    if(s.third) { s.clearTracking(); s.third=false; }
    if(!s.poses.begin(paused(c.rdi))) return;
    c.rax=1;
    s.keepFrame=s.builds;
    s.lastKeep=now;
    ++s.kept;
}
void onBones(Context& c, Clock now) noexcept {
    if(s.third || !s.lastKeep || s.builds-s.keepFrame>2 || now-s.lastKeep>250) return;
    const auto n=static_cast<std::uint32_t>(c.rax);
    if((n!=2 && n!=8) || !c.rbp || !c.rcx || c.rdx!=c.rcx+0x278) return;
    const auto part=get(c.rbp,0x768);
    if(!part || !c.r8 || c.r8!=get(part,0xc8)) return;
    const auto tag=get<std::uint16_t>(part,0x178);
    if(tag!=3 && !(tag==6 && n==2)) return;
    const auto x=get<float>(part,48),y=get<float>(part,52),z=get<float>(part,56);
    if(!(x*x+z*z<0.16f && y>-1.1f && y<0.5f)) return;
    const float a=get<float>(part), b=get<float>(part,4), d=get<float>(part,8);
    if(!(std::abs(std::sqrt(a*a+b*b+d*d)-15.f/256.f)<0.002f)) return;
    if(s.poses.match(get(part,0x180),get(part,0xb0),tag,n,c.rdx,x,y,z))
        c.r8=c.rdx; // Compare a known world slot to itself while paused.
}
void onGather(Context& c, Clock now) noexcept {
    if(s.third || !s.lastKeep || now-s.lastKeep>200 || s.builds-s.keepFrame>3 || !c.r8) return;
    s.hintAt=0;
    const auto count=get<std::uint32_t>(c.r8);
    if(!count || count>65536) return;
    const auto pairs=get(c.r8,8);
    if(!pairs) return;
    unsigned first=0, run=0, groups=0;
    for(unsigned i=0;i<std::min(count,64u);++i) {
        const auto pair=pairs+i*16, rec=get(pair);
        if(!rec) { run=0; continue; }
        const auto tag=get<std::uint8_t>(rec,16);
        if(tag!=1 && tag!=3 && tag!=4) { run=0; continue; }
        const auto flags=get<std::uint16_t>(rec,32);
        if(tag==1) {
            if(flags==2) {
                if(!run) first=i;
                ++run;
            } else {
                if(flags==0x8000 && run==4 && i==first+4) {
                    const auto root=get(pairs+16*first,8), item=get(pair,8);
                    if(root && item && !get<std::uint8_t>(root,64) && !get<std::uint8_t>(item,64)) {
                        if(++groups==1) {
                            s.hint={first,get<Matrix>(root),get<Matrix>(item)};
                            s.hintAt=now;
                        } else s.hintAt=0;
                    }
                }
                run=0;
            }
            continue;
        }
        run=0;
        if(!(flags & (tag==4 ? 0x1000 : 0x8000))) continue;
        const auto addr=get(pair,8);
        if(!addr || get<std::uint8_t>(addr,64)) continue;
        auto m=get<Matrix>(addr);
        const auto scale=std::sqrt(m[0]*m[0]+m[1]*m[1]+m[2]*m[2]);
        if(!(scale>0 && scale<0.15f) || (tag==4 && std::abs(scale-3.f/256.f)>0.002f)) continue;
        const bool block=tag==3 && std::abs(scale-0.08f)<0.001f;
        if(s.history.moveLighting(m,block ? 5.5f : 4.f)) {
            std::memcpy(reinterpret_cast<void*>(addr),m.data(),sizeof m);
            ++s.prepared;
        }
        break;
    }
}
void onUpload(Context& c, Clock now) noexcept {
    const auto n=static_cast<std::uint32_t>(c.rax);
    if(!c.r14 || !n || n>65536) { s.lastBuild=0; s.clearTracking(); return; }
    if(now-s.lastBuild>1000) s.clearTracking();
    s.lastBuild=now;
    ++s.builds;
    s.total=n;
    auto data=std::span(reinterpret_cast<std::uint8_t*>(c.r14),std::size_t(n)*64);
    if(!s.disabled && !s.third && s.lastKeep && s.builds-s.keepFrame<=4 && now-s.lastKeep<=350) {
        const auto pick=selectPlayer(data);
        for(std::size_t j=0;j<data.size();j+=64)
            if(data[j+51]==1 && s.history.restoreDepth(data,j)) ++s.restored;
        const auto extra=s.hintAt && now-s.hintAt<=150 ? equipOffset(data,pick,s.hint) : -1;
        if(extra>=0) {
            data[static_cast<std::size_t>(extra)+51]=2;
            ++s.equipHidden;
        }
        for(std::size_t k=0;k<pick.count;++k) data[pick.selected[k]+51]=2;
        s.body=static_cast<unsigned>(pick.parts);
        s.item=static_cast<unsigned>(pick.count-pick.parts)+(extra>=0);
        s.hand=static_cast<unsigned>(pick.view);
        if(s.body) {
            s.misses=0;
            if(++s.changed==1) report("matched");
        } else if(++s.misses>=12 && s.builds-s.keepFrame<=2) {
            fail("unsupported-model");
        }
    } else if(s.lastKeep) s.clearTracking();
    s.hintAt=0;
    // Make toggles effective between complete builds. Never leave a prepared
    // camera transform or a retained body halfway through this transition.
    if(now>=s.nextPoll) {
        s.nextPoll=now+500;
        s.verbose=GetFileAttributesW(diagnostics)!=INVALID_FILE_ATTRIBUTES;
        bool off=GetFileAttributesW(offFile)!=INVALID_FILE_ATTRIBUTES;
        if(off!=s.disabled) {
            s.disabled=off;
            s.clearTracking();
            report(off ? "off" : "on");
        }
    }
    if(s.verbose && now>=s.nextLog) { s.nextLog=now+2000; report("sample"); }
}

// All state shared across the gather and upload callbacks is synchronized.
// Fail closed on a bad engine pointer. Never continue past a failing memory access.
template<void (*Fn)(Context&,Clock) noexcept>
void callback(Context& c) noexcept {
    if(!running.load()) return;
    AcquireSRWLockExclusive(&lock);
    __try {
        if(running.load() && !s.failed && (!s.disabled || Fn==onUpload))
            Fn(c,GetTickCount64());
    } __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        fail("unexpected-layout");
    }
    ReleaseSRWLockExclusive(&lock);
}

struct Binding { Address offset; safetyhook::MidHookFn handler; };
constexpr Binding sites[]{
    {upload,callback<onUpload>}, {camera,callback<onCamera>}, {compareBones,callback<onBones>},
    {gather,callback<onGather>}, {viewer,callback<onViewer>}
};
using Hooks=std::array<SafetyHookMid,std::size(sites)>;
// Owned explicitly by the mod lifecycle. Avoid unhooking from a CRT destructor
// under the loader lock during process exit.
Hooks* hooks{};
bool release() noexcept {
    running.store(false);
    AcquireSRWLockExclusive(&lock);
    ReleaseSRWLockExclusive(&lock);
    if(!hooks) return true;
    try {
        for(auto it=hooks->rbegin();it!=hooks->rend();++it)
            if(it->enabled() && !it->disable()) return false;
        delete hooks;
        hooks=nullptr;
        return true;
    } catch(...) { return false; }
}
} // namespace
bool start() noexcept {
    if(hooks || !initPaths()) return false;
    s=Scene{};
    image=reinterpret_cast<Address>(GetModuleHandleW(nullptr));
    report("RtxFirstPerson-0.1.0",true);
    try {
        if(!image || !supported()) { fail("version-or-site-mismatch"); return false; }
        hooks=new Hooks{};
        for(std::size_t i=0;i<hooks->size();++i) {
            auto h=SafetyHookMid::create(reinterpret_cast<void*>(image+sites[i].offset), sites[i].handler,
                                         SafetyHookMid::StartDisabled);
            if(!h) { fail("hook-creation-failed"); release(); return false; }
            (*hooks)[i]=std::move(*h);
        }
        for(auto& h:*hooks) {
            if(!h.enable()) { fail("hook-activation-failed"); release(); return false; }
        }
        s.disabled=GetFileAttributesW(offFile)!=INVALID_FILE_ATTRIBUTES;
        AcquireSRWLockExclusive(&lock);
        running.store(true);
        report("ready");
        ReleaseSRWLockExclusive(&lock);
        return true;
    } catch(...) { release(); fail("initialization-failed"); return false; }
}
bool stop() noexcept {
    const bool ok=release();
    report(ok ? "stopped" : "unhook-failed");
    return ok;
}
} // namespace rtx

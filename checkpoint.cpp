// A slot is a versioned machine snapshot. Load into a fresh process so bad
// files can be rejected without touching the running game or in-game saves.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include "checkpoint.h"
#include "saturn.h"
#include "snapshot.h"
#include "settings.h"
#include "actions.h"
#include "stair_camera.h"
#include <algorithm>
#include <ctime>
#include <fstream>
#include <vector>
#include <cstring>

extern bool ds_commit_save(const char*, const char*);
extern bool ds_release_bank();
namespace checkpoint {
int slot = 1;
int requested_profile=-1;
static int active_profile=0;
static std::string location(int index) {
    if (!index) return g_cfg.out;
    return g_cfg.out+"/profile-"+std::to_string(index+1);
}
std::string directory() { return location(active_profile); }
bool select_profile(int index) {
    if (index<0 || index>=profile_count) return false;
    if (index==active_profile) return true;
    auto next=location(index);
    if (index && !CreateDirectoryA(next.c_str(),nullptr) && GetLastError()!=ERROR_ALREADY_EXISTS) return false;
    auto flags=GetFileAttributesA(next.c_str());
    if (flags==INVALID_FILE_ATTRIBUTES || !(flags&FILE_ATTRIBUTE_DIRECTORY)) return false;
    // This is only called at boot and from the idle title screen, before
    // the game reads its files. Never carry cached BUP data across banks.
    if (!ds_release_bank()) return false;
    active_profile=index;
    return true;
}
uint64_t save_at;
bool loading, just_loaded, from_menu, skip_movie, load_backup;
std::string channel;
std::string executable;
int64_t epoch;
namespace {
constexpr uint32_t version=5, usaRevision=0x131030C6;
struct Header {
    uint32_t checksum;
    char magic[8];
    uint32_t format, revision, leadout, size, frame;
};
static_assert(sizeof(Header)==32);
std::string path(int number, bool backup=false) {
    return directory()+"/state-"+std::to_string(number)+(backup ? ".bak.dss" : ".dss");
}
uint32_t checksum(const Header& h,const std::vector<uint8_t>& bytes) {
    const auto p=reinterpret_cast<const uint8_t*>(&h);
    return sh2_crc32(bytes.data(),bytes.size(),sh2_crc32(p+4,sizeof h-4));
}

// Version 3 indexes the already composed frame. Version 2 has the same
// payload, but no index. Never deserialize into the running game for a preview.
struct StateFile {
    Header h{};
    std::vector<uint8_t> bytes;
    FILETIME modified{};

    bool picture(size_t pos, Preview* out) const {
        if (pos<0x200000 || pos>bytes.size() || bytes.size()-pos<12) return false;
        uint32_t dims[3];
        std::memcpy(dims,bytes.data()+pos,12);
        const auto [w,height,count]=dims;
        if ((w!=320 && w!=352 && w!=640 && w!=704) ||
            (height!=224 && height!=240 && height!=256 && height!=448 && height!=480 && height!=512) ||
            count!=w*height || count>(bytes.size()-pos-12)/4) return false;
        if (out) {
            out->w=int(w); out->h=int(height);
            out->pixels.resize(count);
            std::memcpy(out->pixels.data(),bytes.data()+pos+12,count*4);
        }
        return true;
    }
    void preview(Preview& out) const {
        if (h.frame) { picture(h.frame,&out); return; }
        // Old files store width, height, count and contiguous XRGB pixels.
        // Accept only an unambiguous match after the two work RAM banks.
        size_t index=0;
        for (size_t i=0x200000; i+12<=bytes.size(); ++i) {
            if ((bytes[i+1]!=1 && bytes[i+1]!=2) || !picture(i,nullptr)) continue;
            uint32_t count;
            std::memcpy(&count,bytes.data()+i+8,4);
            bool rgb=true;
            for (size_t j=0;j<count;++j)
                if (bytes[i+15+j*4]) { rgb=false; break; }
            if (!rgb) continue;
            if (index) return;
            index=i;
        }
        if (index) picture(index,&out);
    }
    Status read(const std::string& file) {
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (!GetFileAttributesExA(file.c_str(),GetFileExInfoStandard,&attr))
            return GetLastError()==ERROR_FILE_NOT_FOUND ? Status::Empty : Status::Unreadable;
        modified=attr.ftLastWriteTime;
        std::ifstream f(file,std::ios::binary|std::ios::ate);
        if (!f) return Status::Unreadable;
        const auto size=f.tellg();
        if (size<std::streamoff(sizeof h)) return Status::Invalid;
        if (!f.seekg(0) || !f.read(reinterpret_cast<char*>(&h),sizeof h)) return Status::Unreadable;
        if (std::memcmp(h.magic,"DSSNAP\0",8)) return Status::Invalid;
        if ((h.format<2 || h.format>version) || h.revision!=usaRevision ||
            h.leadout!=cdrom_leadout()) return Status::Incompatible;
        if (h.size<0x200000 || h.size>snapshot::limit ||
            size!=std::streamoff(sizeof h+h.size)) return Status::Invalid;
        bytes.resize(h.size);
        if (!f.read(reinterpret_cast<char*>(bytes.data()),bytes.size())) return Status::Unreadable;
        if (h.checksum!=checksum(h,bytes) ||
            (h.format==2 ? h.frame!=0 : !picture(h.frame,nullptr))) return Status::Invalid;
        return Status::Ready;
    }
};

void transfer(snapshot::Archive& a, uint32_t format) {
    using namespace snapshot;
    a(epoch,skip_movie);
    require(epoch>0 && epoch<32503400000LL);
    core(a);
    machine(a);
    bios(a);
    mmio(a);
    onchip(a);
    scu(a);
    scudsp(a);
    smpc(a);
    cdblock(a);
    video(a);
    vdp1(a);
    vdp2(a);
    sound(a);
    scsp(a);
    if (format>=3) actions::state(a);
    if (format>=4) stair_camera::state(a,format);
    require(sat_vblanks()>0 && a.pos==a.bytes.size());
}

// Only graphics and disc setup can overlap the confirmation prompt.
// The parent changes waiting to zero on confirmation. Until that point
// the child must not read the slot, open a save bank or show its window.
constexpr LONG done=1001, aborted=-1, waiting=-3;
volatile LONG* status;
HANDLE mapping;
SDL_Process* worker;
Uint64 requested;
struct Preparation {
    int number=0,profile=0;
    bool backup=false;
    Uint64 deadline=0;
} prepared;
bool connect(bool owner) {
    std::string name="Local\\DarkSaviorState-"+channel;
    mapping=owner ? CreateFileMappingA(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(LONG),name.c_str())
                  : OpenFileMappingA(FILE_MAP_WRITE,FALSE,name.c_str());
    if (!mapping) return false;
    if(owner && GetLastError()==ERROR_ALREADY_EXISTS){
        CloseHandle(mapping);
        mapping=nullptr;
        return false;
    }
    status=static_cast<LONG*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(LONG)));
    if (!status) { CloseHandle(mapping); mapping=nullptr; return false; }
    return true;
}
void disconnect() {
    if (status) UnmapViewOfFile(const_cast<LONG*>(status));
    if (mapping) CloseHandle(mapping);
    status=nullptr;
    mapping=nullptr;
    if (worker) SDL_DestroyProcess(worker);
    worker=nullptr;
    prepared={};
}
} // namespace

Preview inspect(int number,bool backup) {
    Preview out;
    try {
        StateFile file;
        out.status=file.read(path(number,backup));
        if (out.ready()) {
            file.preview(out);
            SYSTEMTIME utc{},local{};
            if (FileTimeToSystemTime(&file.modified,&utc) &&
                SystemTimeToTzSpecificLocalTime(nullptr,&utc,&local)) {
                static constexpr const wchar_t* months[]={L"Jan",L"Feb",L"Mar",L"Apr",L"May",L"Jun",
                    L"Jul",L"Aug",L"Sep",L"Oct",L"Nov",L"Dec"};
                wchar_t buf[48];
                std::swprintf(buf,48,L"%02u %ls %04u   %02u:%02u:%02u",local.wDay,
                    months[local.wMonth-1],local.wYear,local.wHour,local.wMinute,local.wSecond);
                out.time=buf;
            }
        }
    } catch (const std::exception&) { out.status=Status::Unreadable; }
    return out;
}

bool join_request(){
    return loading && connect(false) && InterlockedCompareExchange(status,0,0)!=aborted;
}

bool await_confirmation(){
    if(!from_menu)return true;
    if(!status)return false;
    const Uint64 deadline=SDL_GetTicks()+4000;
    while(InterlockedCompareExchange(status,0,0)==waiting){
        if(SDL_GetTicks()>=deadline){
            // A parent may have exited or moved to a different selection.
            if(InterlockedCompareExchange(status,aborted,waiting)==waiting)return false;
            break;
        }
        SDL_Delay(2);
    }
    return InterlockedCompareExchange(status,0,0)==0 &&
           select_profile(settings::opt[settings::SaveProfile]);
}

bool begin() {
    if(requested_profile>=0)settings::opt[settings::SaveProfile]=requested_profile;
    if(!from_menu && !select_profile(settings::opt[settings::SaveProfile])){
        sat_note("Cannot open the selected save profile");
        return false;
    }
    if (!epoch) epoch=int64_t(std::time(nullptr));
    skip_movie=settings::opt[settings::Skip];
    return !loading || (!g_cfg.realtime && (!from_menu || status));
}

bool save() {
    if (loading || !sat_vblanks() || g_cfg.realtime) return false;
    try {
        std::vector<uint8_t> data;
        data.reserve(8*1024*1024);
        snapshot::Archive a{data,false};
        // Only a step in progress needs camera data.
        const uint32_t format=stair_camera::active() ? version : 3;
        transfer(a,format);
        Header h{0,"DSSNAP",format,usaRevision,cdrom_leadout(),uint32_t(data.size()),uint32_t(a.frame_offset)};
        h.checksum=checksum(h,data);
        const std::string dest=path(slot), temp=dest+".tmp", previous=path(slot,true);
        const auto status=StateFile{}.read(dest);
        // Never cover an unreadable/incompatible file, or rotate a damaged
        // current state onto a working recovery copy.
        if (status==Status::Unreadable || status==Status::Incompatible) return false;
        std::ofstream file(temp,std::ios::binary|std::ios::trunc);
        file.write(reinterpret_cast<const char*>(&h),sizeof h);
        file.write(reinterpret_cast<const char*>(data.data()),data.size());
        file.close();
        if (!file) return false;
        if (status==Status::Ready) {
            // Same directory, one Windows replace operation. The old file
            // retains its own last-write time and its embedded frame.
            if (!ReplaceFileA(dest.c_str(),temp.c_str(),previous.c_str(),0,nullptr,nullptr)) {
                sat_note("Could not replace state %d with backup (Windows error %lu)",slot,GetLastError());
                return false;
            }
        } else if (!ds_commit_save(temp.c_str(),dest.c_str())) return false;
        sat_note("Snapshot saved: %s at field %llu (%u bytes)",dest.c_str(),sat_vblanks(),h.size);
        return true;
    } catch (const std::exception& e) {
        sat_note("Cannot save state: %s",e.what());
        return false;
    }
}

bool restore() {
    using snapshot::require;
    try {
        // Only startup in the new process enters this path. Validate the full
        // file before decoding any CPU or device, then rebuild the call chain.
        StateFile file;
        require(file.read(path(slot,load_backup))==Status::Ready);
        snapshot::Archive a{file.bytes,true};
        transfer(a,file.h.format);
        require(!file.h.frame || file.h.frame==a.frame_offset);
        if (status && InterlockedCompareExchange(status,1000,0)!=0) return false;
        sat_note("Snapshot restored directly at field %llu (%u bytes)",sat_vblanks(),file.h.size);
        return true;
    } catch (const std::exception& e) {
        sat_note("Cannot load state %d: %s",slot,e.what());
        return false;
    }
}

void loaded() {
    loading=false;
    just_loaded=true;
    sat_note("Snapshot resumed at field %llu",sat_vblanks());
}

static bool launch(int target,bool backup,bool early) {
    if (g_cfg.realtime || worker || target<1 || target>3 ||
        GetFileAttributesA(path(target,backup).c_str())==INVALID_FILE_ATTRIBUTES)return false;
    channel=std::to_string(GetCurrentProcessId())+"-"+std::to_string(SDL_GetTicksNS());
    if (!connect(true)) return false;
    InterlockedExchange(status,early?waiting:0);
    // Resume in the same build even when two players share a saves folder.
    auto number=std::to_string(target), scale=std::to_string(g_cfg.scale);
    auto profile=std::to_string(active_profile+1);
    std::vector<const char*> args{executable.c_str(),"--cue",g_cfg.cue.c_str(),backup ? "--restore-backup" : "--restore-slot",number.c_str(),
                                  "--checkpoint-channel",channel.c_str(),"--restore-profile",profile.c_str(),"--scale",scale.c_str()};
    if (g_cfg.out!="saves") args.insert(args.end(),{"--out",g_cfg.out.c_str()});
    args.push_back(nullptr);
    worker=SDL_CreateProcess(args.data(),false);
    if (!worker) { disconnect(); return false; }
    if(early)prepared={target,active_profile,backup,SDL_GetTicks()+3500};
    return true;
}

void discard_preparation(){
    if(!prepared.number)return;
    InterlockedCompareExchange(status,aborted,waiting);
    disconnect();
}

void expire_preparation(){
    if(prepared.number && SDL_GetTicks()>=prepared.deadline)discard_preparation();
}

void prepare(int number,bool backup){
    discard_preparation();
    launch(number,backup,true);
}

bool request(bool backup) {
    requested=SDL_GetTicksNS();
    expire_preparation();
    if(prepared.number){
        int code;
        if(prepared.number==slot && prepared.profile==active_profile && prepared.backup==backup &&
           !SDL_WaitProcess(worker,false,&code) && InterlockedCompareExchange(status,0,waiting)==waiting){
            prepared={};
            sat_note("Confirmed prepared state load");
            return true;
        }
        discard_preparation();
    }
    return launch(slot,backup,false);
}

void cancel() {
    if (!status) return;
    LONG old;
    do { old=InterlockedCompareExchange(status,0,0); }
    while (old!=done && InterlockedCompareExchange(status,aborted,old)!=old);
}

int progress() {
    if (!worker) return -1;
    LONG value=InterlockedCompareExchange(status,0,0);
    if (value==done) {
        sat_note("State handoff ready in %.1f ms",double(SDL_GetTicksNS()-requested)/1e6);
        disconnect();
        return done;
    }
    int code=0;
    if (SDL_WaitProcess(worker,false,&code)) {
        disconnect();
        return value==aborted ? -2 : -1;
    }
    return std::max(0L,value);
}

void ready() {
    just_loaded=false;
    if (status) {
        if (InterlockedCompareExchange(status,done,1000)!=1000) std::_Exit(4);
        disconnect();
    }
}
} // namespace checkpoint

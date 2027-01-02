// A slot is a versioned machine snapshot. Only guest state changes during
// a restore. The mounted disc, host resources and save bank stay live.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <SDL3/SDL.h>
#include "checkpoint.h"
#include "achievements.h"
#include "saturn.h"
#include "snapshot.h"
#include "settings.h"
#include "actions.h"
#include "stair_camera.h"
#include <algorithm>
#include <ctime>
#include <fstream>
#include <optional>
#include <vector>
#include <cstring>

extern bool ds_commit_save(const char*, const char*);
extern bool ds_release_bank();
namespace checkpoint {
int slot = 1;
int requested_profile=-1;
static int active_profile=0;
static void forget_undo();
static std::string location(int index) {
    if (!index) return g_cfg.out;
    return g_cfg.out+"/profile-"+std::to_string(index+1);
}
std::string directory() { return location(active_profile); }
ProfileInfo profile_info(int index) {
    ProfileInfo info;
    if(index<0 || index>=profile_count)return info;
    const auto folder=location(index)+"/";
    // The picker only counts files. Never mount a bank or decode snapshots
    // while browsing. The cards check compatibility once the user switches.
    auto present=[&](const std::string& name){
        auto flags=GetFileAttributesA((folder+name).c_str());
        return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_DIRECTORY);
    };
    info.bank=present("backup.bin");
    for(int n=1;n<=3;++n)info.states+=present("state-"+std::to_string(n)+".dss");
    return info;
}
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
    forget_undo();
    active_profile=index;
    return true;
}
uint64_t save_at;
bool loading, just_loaded, skip_movie;
Source source=Source::Slot;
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
    else if (a.reading) actions::reset();
    if (a.reading) stair_camera::reset();
    if (format>=4) stair_camera::state(a,format);
    require(sat_vblanks()>0 && a.pos==a.bytes.size());
}

// Capture while the live call chain still exists. The same representation
// serves disk saves, one-step undo, and recovery from a bad device record.
void capture(StateFile& file) {
    file.bytes.reserve(6*1024*1024);
    snapshot::Archive a{file.bytes,false};
    const uint32_t format=stair_camera::active() ? version : 3;
    transfer(a,format);
    file.h=Header{0,"DSSNAP",format,usaRevision,cdrom_leadout(),uint32_t(a.pos),uint32_t(a.frame_offset)};
}

struct Load {
    StateFile target, previous;
    Uint64 start;
};
std::optional<Load> pending;
std::optional<StateFile> undo;
} // namespace

static void forget_undo() { undo.reset(); }
bool can_undo() { return undo.has_value(); }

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

bool begin() {
    if(requested_profile>=0)settings::opt[settings::SaveProfile]=requested_profile;
    if(!select_profile(settings::opt[settings::SaveProfile])){
        sat_note("Cannot open the selected save profile");
        return false;
    }
    if (!epoch) epoch=int64_t(std::time(nullptr));
    skip_movie=settings::opt[settings::Skip];
    return !loading || !g_cfg.realtime;
}

bool save() {
    if (loading || !sat_vblanks() || g_cfg.realtime) return false;
    try {
        StateFile image;
        capture(image);
        auto& h=image.h;
        auto& data=image.bytes;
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

// F9 and the state menu run on the master at the same boundary as save().
// Reject file errors here, before unwinding either CPU. No slot is touched
// until confirmation and the exact bytes checked here are the ones applied.
bool request(Source target) {
    if (loading || g_cfg.realtime || !sat_vblanks() || target==Source::Recovery) return false;
    try {
        Load next;
        next.start=SDL_GetTicksNS();
        if (target==Source::Undo) {
            if (!undo) return false;
        } else if (next.target.read(path(slot,target==Source::Backup))!=Status::Ready) {
            return false;
        }
        capture(next.previous);
        pending.emplace(std::move(next));
        source=target;
        loading=true;
        return true;
    } catch (const std::exception& e) {
        sat_note("Cannot prepare state load: %s",e.what());
        return false;
    }
}

// Only the outer dispatch loop may install CPU stacks. Until the restored
// master reaches the saved video boundary, keep the previous image intact.
bool restore() {
    try {
        StateFile disk;
        if (!pending) snapshot::require(disk.read(path(slot,source==Source::Backup))==Status::Ready);
        auto& file=!pending ? disk : source==Source::Recovery ? pending->previous :
                   source==Source::Undo ? *undo : pending->target;
        resume::next[0]=resume::next[1]=nullptr;
        snapshot::Archive a{file.bytes,true};
        transfer(a,file.h.format);
        snapshot::require(!file.h.frame || file.h.frame==a.frame_offset);
        sat_note("Snapshot restored directly at field %llu (%u bytes)",sat_vblanks(),file.h.size);
        return true;
    } catch (const std::exception& e) {
        sat_note("Cannot load state %d: %s",slot,e.what());
        return false;
    }
}

bool recover() {
    if (!pending || source==Source::Recovery) return false;
    source=Source::Recovery;
    sat_note("Restoring previous game after rejected load");
    return restore();
}

void loaded() {
    if (source!=Source::Recovery) achievements::restored();
    if (pending) {
        if (source==Source::Undo) undo.reset();
        else if (source!=Source::Recovery) undo.emplace(std::move(pending->previous));
        const auto start=pending->start;
        pending.reset();
        sat_note("In-place restore reached saved frame in %.2f ms",double(SDL_GetTicksNS()-start)/1e6);
    }
    loading=false;
    just_loaded=!g_cfg.headless;
    sat_note("Snapshot resumed at field %llu",sat_vblanks());
}
} // namespace checkpoint

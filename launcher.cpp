// Windows entry point. The runtime and the recompiled game share this process.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <d3d11.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_filesystem.h>
#include "saturn.h"
#include "checkpoint.h"
#include "achievements.h"
#include "stair_camera.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <string>
#include <vector>

namespace fs = std::filesystem;
int ds_run(int argc, char** argv);
static bool interactive;
static bool remember;
static fs::path selection;

static bool open_folder(const fs::path& dir) {
    std::error_code error;
    fs::create_directory(dir,error);
    if (error || !fs::is_directory(dir,error)) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",dir.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32;
}
bool ds_open_screenshots(const std::string& output) {
    return open_folder(fs::absolute(fs::u8path(output)));
}
bool ds_open_recordings(const std::string& output) {
    return open_folder(fs::u8path(output)/"Recordings");
}

// Don't let the Windows renderer build up extra frames of presentation lag.
void ds_limit_queue(SDL_Renderer* renderer) {
    auto* device = static_cast<ID3D11Device*>(SDL_GetPointerProperty(SDL_GetRendererProperties(renderer),
        SDL_PROP_RENDERER_D3D11_DEVICE_POINTER, nullptr));
    if (!device) return;
    IDXGIDevice1* queue = nullptr;
    if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice1), reinterpret_cast<void**>(&queue)))) {
        UINT frames = 0;
        if (SUCCEEDED(queue->SetMaximumFrameLatency(1)) && SUCCEEDED(queue->GetMaximumFrameLatency(&frames)))
            sat_note("D3D11 maximum frame latency: %u", unsigned(frames));
        queue->Release();
    }
}

bool ds_commit_save(const char* stage, const char* target) {
    return MoveFileExA(stage, target, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

static std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

static void error(const char* message) {
    std::fprintf(stderr, "%s\n", message);
    if (interactive) MessageBoxA(nullptr, message, "Dark Savior", MB_OK | MB_ICONERROR);
}

void ds_fatal_dialog() {
    if (interactive && !checkpoint::loading) error("The port stopped unexpectedly. Check the most recent run log in the PC folder.");
}

static fs::path pick_image() {
    wchar_t filename[32768]{};
    OPENFILENAMEW options{};
    options.lStructSize = sizeof options;
    options.lpstrTitle = L"Choose Dark Savior (USA) - MK-81304 V1.000";
    options.lpstrFilter = L"Saturn disc images (*.cue, *.iso, *.bin)\0*.cue;*.iso;*.bin\0";
    options.lpstrFile = filename;
    options.nMaxFile = 32768;
    options.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    return GetOpenFileNameW(&options) ? fs::path(filename) : fs::path();
}

bool ds_open_disc(const std::string& file,void (*prepare)()=nullptr) {
    if (!cdrom_open(file)) {
        error("Cannot read the disc. Choose Dark Savior (USA) and keep both BIN files beside the CUE.");
        return false;
    }
    CdTrack tracks[3]{};
    int count = cdrom_tracks(tracks, 3);
    if (count < 1 || tracks[0].fad != 150 || tracks[0].ctrladr != 0x41 ||
        (count == 2 && (tracks[1].fad != 50450 || tracks[1].ctrladr != 1 || cdrom_leadout() < 162307))
        || count > 2 || cdrom_leadout() < 50135) {
        error("Unexpected track layout or truncated disc. Check the data and audio tracks of MK-81304.");
        return false;
    }
    // Check only user sectors, so the same program accepts cooked and raw images.
    uint32_t crc = 0;
    uint8_t sector[2352];
    if (!cdrom_read(150,sector) || std::memcmp(sector + 16, "SEGA SEGASATURN ", 16) ||
        std::memcmp(sector + 48, "MK-81304  V1.000", 16) || std::memcmp(sector + 80, "JTU", 3)) {
        error("Expected Dark Savior (USA), MK-81304 V1.000. Use the CUE or an original data-track ISO.");
        return false;
    }
    extern bool ds_data_crc(uint32_t,uint32_t,uint32_t&);
    auto validate=[&]{return ds_data_crc(150,49985,crc) && crc==0x131030c6u;};
    bool valid;
    if (prepare) {
        // Only the disc worker reads the track. Keep SDL and Direct3D on
        // the main thread. Join before the CD block or a snapshot can use it.
        auto scan=std::async(std::launch::async | std::launch::deferred,validate);
        prepare();
        valid=scan.get();
    } else valid=validate();
    if (!valid) {
        error("Data check failed. This build needs unmodified USA MK-81304 V1.000 game data.");
        return false;
    }
    std::fprintf(stderr, "Dark Savior (USA)  MK-81304 V1.000  data CRC %08X  %s\n",
                 crc, count == 1 ? "data only" : "CUE + audio");
    if (count == 1 && remember)
        MessageBoxA(nullptr, "This image has no CD audio. Select the original CUE to include it.",
                    "Dark Savior", MB_OK | MB_ICONINFORMATION);
    if (remember) {
        std::ofstream config("disc.txt", std::ios::binary);
        config << utf8(selection) << '\n';
    }
    return true;
}

static int launch() {
    if (std::getenv("DS_TEST_WINDOW")) std::setvbuf(stderr,nullptr,_IONBF,0);
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!args) return 2;
    std::vector<std::string> pass{"DarkSavior"};
    bool check = false, headless = false, custom_out = false, choose = false, scripted = false;
    for (int i = 1; i < argc; ++i) {
        std::wstring a = args[i];
        if (a==L"--restore-profile") {
            if(++i==argc || std::wcslen(args[i])!=1 || *args[i]<L'1' || *args[i]>=L'1'+checkpoint::profile_count){
                LocalFree(args);
                return 2;
            }
            checkpoint::requested_profile=*args[i]-L'1';
            continue;
        }
        if (a == L"--initial-clock") {
            if (++i==argc) return 2;
            checkpoint::epoch=std::stoll(args[i]);
            if (checkpoint::epoch<=0 || checkpoint::epoch>=32503400000LL) return 2;
            continue;
        }
        if (a == L"--restore-slot" || a == L"--restore-backup" || a == L"--checkpoint-at" || a == L"--slot") {
            if (++i == argc) { LocalFree(args); return 2; }
            std::wstring value=args[i];
            if (a == L"--checkpoint-at") checkpoint::save_at=std::stoull(value);
            else {
                if (value.size()!=1 || value[0]<L'1' || value[0]>L'3') return 2;
                checkpoint::slot=int(value[0]-L'0');
                if (a == L"--restore-slot" || a == L"--restore-backup") {
                    checkpoint::loading=true;
                    checkpoint::source=a == L"--restore-backup" ? checkpoint::Source::Backup : checkpoint::Source::Slot;
                }
            }
            continue;
        }
        if (a == L"--check") { check = true; continue; }
        if (a == L"--no-stair-camera") { stair_camera::set_level(stair_camera::Off); continue; }
        if (a == L"--normal-stair-camera") { stair_camera::set_level(stair_camera::Normal); continue; }
        if (a == L"--choose") { choose = true; continue; }
        if (a == L"--cue" || a == L"--iso") {
            if (i + 1 == argc) { LocalFree(args); return 2; }
            selection = args[++i];
            continue;
        }
        if ((i == 1 || check) && selection.empty() && !a.empty() && a.front() != L'-') {
            selection = args[i];
            remember = true;
            continue;
        }
        if (a == L"--headless") headless = true;
        if (a == L"--input" || a == L"--vblanks") scripted = true;
        if (a == L"--out") custom_out = true;
        pass.push_back(utf8(args[i]));
    }
    LocalFree(args);
    if (checkpoint::epoch && !headless) return 2;
    interactive = !headless && !check && !std::getenv("DS_TEST_WINDOW");
    if (!selection.empty()) selection = fs::absolute(selection);
    wchar_t self[32768]{};
    const auto length=GetModuleFileNameW(nullptr, self, 32768);
    if(!length || length>=32768)return 2;
    fs::path home = fs::path(self).parent_path();
    if (!custom_out) {
        fs::current_path(home);
        pass.insert(pass.end(), {"--out", headless ? "checks" : "saves"});
    }
    if (selection.empty() && !choose && !check) {
        std::ifstream config(home / "disc.txt");
        std::string path;
        if (std::getline(config, path) && !path.empty()) selection = fs::u8path(path);
    }
    if (interactive && (choose || selection.empty() || !fs::is_regular_file(selection))) {
        selection = pick_image();
        remember = true;
        if (selection.empty()) return 0;
    }
    if (selection.empty() || !fs::is_regular_file(selection)) {
        error("Provide an existing CUE, ISO or data BIN.");
        return 2;
    }
    if (!interactive || custom_out) remember = false;
    if (check) return ds_open_disc(utf8(selection)) ? 0 : 2;
    if (!custom_out) fs::create_directories(headless ? "checks" : "saves");
    const char* log=checkpoint::loading ? "last-restore.log" : "last-run.log";
    if (interactive && !custom_out) {
        // Keep one run for diagnosing a hang after the player relaunches.
        if (!checkpoint::loading) MoveFileExA(log, "previous-run.log", MOVEFILE_REPLACE_EXISTING);
        if (std::freopen(log, "w", stderr)) std::setvbuf(stderr, nullptr, _IONBF, 0);
    }
    pass.insert(pass.end(), {"--cue", utf8(selection)});
    std::vector<char*> argv;
    for (auto& value : pass) argv.push_back(value.data());
    achievements::Session session(interactive && !scripted);
    return ds_run(int(argv.size()), argv.data());
}

int main() {
    try {
        return launch();
    } catch (const std::exception& e) {
        error(e.what());
        return 2;
    }
}

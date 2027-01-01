// The game thread owns SDL and the D3D context. A worker encodes and
// finalizes a private MP4. It never reads the audio device or the desktop.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "recording.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace recording {
namespace {
using Microsoft::WRL::ComPtr;
namespace fs=std::filesystem;
constexpr int rate=44100;
constexpr int frameBytes=width*height*3/2; // NV12, 8-bit 4:2:0
constexpr size_t queueLimit=60;
constexpr uint64_t units=10000000; // Media Foundation uses 100 ns ticks.
constexpr uint64_t videoTime(uint64_t n){return n*units*1001/60000;}
constexpr uint64_t audioTime(uint64_t n){return n*units/rate;}
constexpr uint64_t pair32(unsigned a,unsigned b){return (uint64_t(a)<<32)|b;}

void check(HRESULT result){
    if(FAILED(result))throw result;
}

// Keep the player usable on Windows editions without the Media Feature Pack.
// The import library is only used for constants. Load the codecs on first use.
template<typename T>
T api(HMODULE module,const char* name){
    auto fn=module ? GetProcAddress(module,name) : nullptr;
    if(!fn)throw HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    return reinterpret_cast<T>(fn);
}
struct Media {
    HMODULE platform=LoadLibraryExW(L"mfplat.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE rw=LoadLibraryExW(L"mfreadwrite.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    decltype(&MFStartup) startup=api<decltype(startup)>(platform,"MFStartup");
    decltype(&MFShutdown) shutdown=api<decltype(shutdown)>(platform,"MFShutdown");
    decltype(&MFCreateAttributes) attributes=api<decltype(attributes)>(platform,"MFCreateAttributes");
    decltype(&MFCreateMediaType) type=api<decltype(type)>(platform,"MFCreateMediaType");
    decltype(&MFCreateSample) sample=api<decltype(sample)>(platform,"MFCreateSample");
    decltype(&MFCreateMemoryBuffer) buffer=api<decltype(buffer)>(platform,"MFCreateMemoryBuffer");
    decltype(&MFCreateSinkWriterFromURL) create=api<decltype(create)>(rw,"MFCreateSinkWriterFromURL");
};
const Media& media(){
    static const Media instance;
    return instance;
}
struct Apartment {
    Apartment(){check(CoInitializeEx(nullptr,COINIT_MULTITHREADED));}
    ~Apartment(){CoUninitialize();}
};
struct Platform {
    Platform(){check(media().startup(MF_VERSION,MFSTARTUP_FULL));}
    ~Platform(){media().shutdown();}
};

struct Frame {
    std::unique_ptr<uint8_t[]> pixels;
    std::vector<int16_t> pcm;
    // Convert during readback, avoiding a full extra BGRA copy and letting
    // a second of video fit in the startup queue even on a cold encoder.
    bool convert(SDL_PixelFormat format,const void* source,int pitch){
        return SDL_ConvertPixelsAndColorspace(width,height,format,SDL_COLORSPACE_SRGB,0,
            source,pitch,SDL_PIXELFORMAT_NV12,SDL_COLORSPACE_BT709_LIMITED,0,pixels.get(),width);
    }
};
struct Encoder {
    ComPtr<IMFSinkWriter> writer;
    DWORD picture=0,sound=0;
    uint64_t frames=0,samples=0;

    ComPtr<IMFMediaType> videoType(bool output){
        ComPtr<IMFMediaType> t;
        check(media().type(&t));
        check(t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video));
        check(t->SetGUID(MF_MT_SUBTYPE,output?MFVideoFormat_H264:MFVideoFormat_NV12));
        check(t->SetUINT64(MF_MT_FRAME_SIZE,pair32(width,height)));
        check(t->SetUINT64(MF_MT_FRAME_RATE,pair32(60000,1001)));
        check(t->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO,pair32(1,1)));
        check(t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive));
        check(t->SetUINT32(MF_MT_VIDEO_PRIMARIES,MFVideoPrimaries_BT709));
        check(t->SetUINT32(MF_MT_TRANSFER_FUNCTION,MFVideoTransFunc_709));
        check(t->SetUINT32(MF_MT_YUV_MATRIX,MFVideoTransferMatrix_BT709));
        check(t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE,MFNominalRange_16_235));
        if(output)check(t->SetUINT32(MF_MT_AVG_BITRATE,48000000));
        return t;
    }
    ComPtr<IMFMediaType> audioType(bool output){
        ComPtr<IMFMediaType> t;
        check(media().type(&t));
        check(t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Audio));
        check(t->SetGUID(MF_MT_SUBTYPE,output?MFAudioFormat_AAC:MFAudioFormat_PCM));
        check(t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS,2));
        check(t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND,rate));
        check(t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE,16));
        check(t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND,output?24000:rate*4));
        if(!output)check(t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT,4));
        return t;
    }
    void open(const fs::path& path,bool hardware){
        // MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS isn't in older MinGW headers.
        static constexpr GUID accelerate={0xa634a91c,0x822b,0x41b9,{0xa4,0x94,0x4d,0xe4,0x64,0x36,0x12,0xb0}};
        ComPtr<IMFAttributes> options;
        check(media().attributes(&options,1));
        check(options->SetUINT32(accelerate,hardware));
        check(media().create(path.c_str(),nullptr,options.Get(),&writer));
        check(writer->AddStream(videoType(true).Get(),&picture));
        check(writer->AddStream(audioType(true).Get(),&sound));
        check(writer->SetInputMediaType(picture,videoType(false).Get(),nullptr));
        check(writer->SetInputMediaType(sound,audioType(false).Get(),nullptr));
        check(writer->BeginWriting());
    }
    void write(DWORD stream,uint64_t start,uint64_t end,const void* data,DWORD size){
        ComPtr<IMFMediaBuffer> bytes;
        check(media().buffer(size,&bytes));
        BYTE* dst=nullptr;
        check(bytes->Lock(&dst,nullptr,nullptr));
        std::memcpy(dst,data,size);
        check(bytes->Unlock());
        check(bytes->SetCurrentLength(size));
        ComPtr<IMFSample> sample;
        check(media().sample(&sample));
        check(sample->AddBuffer(bytes.Get()));
        check(sample->SetSampleTime(start));
        check(sample->SetSampleDuration(end-start));
        check(writer->WriteSample(stream,sample.Get()));
    }
    void submit(const Frame& f){
        // Both clocks start at zero, use absolute integer positions, and
        // advance only while the game produces fields and stereo samples.
        write(picture,videoTime(frames),videoTime(frames+1),f.pixels.get(),frameBytes);
        ++frames;
        if(!f.pcm.empty()){
            uint64_t next=samples+f.pcm.size()/2;
            write(sound,audioTime(samples),audioTime(next),f.pcm.data(),DWORD(f.pcm.size()*2));
            samples=next;
        }
    }
};


// Read the previous field after presentation. No Map of the image we just
// submitted, and no use of the immediate context on the encoder thread.
struct Target {
    SDL_Texture* texture=nullptr;
    ID3D11Texture2D* source=nullptr;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> staging;
    ~Target(){if(texture)SDL_DestroyTexture(texture);}
    bool open(SDL_Renderer* renderer){
        texture=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_TARGET,width,height);
        if(!texture)return false;
        source=static_cast<ID3D11Texture2D*>(SDL_GetPointerProperty(
            SDL_GetTextureProperties(texture),SDL_PROP_TEXTURE_D3D11_TEXTURE_POINTER,nullptr));
        if(source){
            D3D11_TEXTURE2D_DESC d;
            source->GetDesc(&d);
            if(d.Format==DXGI_FORMAT_B8G8R8A8_UNORM && d.Width==width && d.Height==height){
                ComPtr<ID3D11Device> dev;
                source->GetDevice(&dev);
                d.Usage=D3D11_USAGE_STAGING;
                d.BindFlags=d.MiscFlags=0;
                d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                if(SUCCEEDED(dev->CreateTexture2D(&d,nullptr,&staging)))
                    dev->GetImmediateContext(&context);
            }
        }
        return true;
    }
    bool capture(SDL_Renderer* r,void (*draw)(int,int),Frame& frame){
        if(!SDL_SetRenderTarget(r,texture))return false;
        draw(width,height);
        bool ok=false;
        if(context){
            ok=SDL_FlushRenderer(r);
            if(ok)context->CopyResource(staging.Get(),source);
        }else if(auto* pixels=SDL_RenderReadPixels(r,nullptr)){
            ok=pixels->w==width && pixels->h==height &&
                frame.convert(pixels->format,pixels->pixels,pixels->pitch);
            SDL_DestroySurface(pixels);
        }
        return SDL_SetRenderTarget(r,nullptr) && ok;
    }
    bool read(Frame& frame){
        if(!context)return true;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped)))return false;
        bool ok=frame.convert(SDL_PIXELFORMAT_ARGB8888,mapped.pData,mapped.RowPitch);
        context->Unmap(staging.Get(),0);
        return ok;
    }
};

struct Take {
    std::unique_ptr<Target> target;
    fs::path path;
    std::thread worker;
    std::mutex lock;
    std::condition_variable wake;
    std::deque<Frame> ready,spare;
    bool closing=false;
    std::atomic<bool> done=false;
    Frame pending;
    uint64_t fields=0;
    const wchar_t* interrupted=nullptr;
    // The game thread reads these results only after joining the worker.
    HRESULT error=S_OK;
    uint64_t written=0;
    void encode(){
        try {
            const auto start=SDL_GetTicks();
            Apartment apartment;
            Platform platform;
            Encoder encoder;
            try {
                encoder.open(path,true);
            } catch(HRESULT) {
                encoder.writer.Reset();
                encoder.open(path,false);
            }
            std::fprintf(stderr,"Recording encoder ready in %llu ms\n",(unsigned long long)(SDL_GetTicks()-start));
            for(;;){
                Frame frame;
                {
                    std::unique_lock guard(lock);
                    wake.wait(guard,[this]{return closing || !ready.empty();});
                    if(ready.empty())break;
                    frame=std::move(ready.front());
                    ready.pop_front();
                }
                wake.notify_one();
                encoder.submit(frame);
                frame.pcm.clear();
                std::lock_guard guard(lock);
                if(spare.size()<2)spare.push_back(std::move(frame));
            }
            if(encoder.frames)check(encoder.writer->Finalize());
            written=encoder.frames;
        } catch(HRESULT hr) {
            error=hr;
        } catch(...) {
            error=E_FAIL;
        }
        if(!written){
            std::error_code ec;
            fs::remove(path,ec);
        }
        {
            std::lock_guard guard(lock);
            done=true;
        }
        wake.notify_all();
    }
    // Pair the field with the samples produced until the next VBlank. No
    // silence from the device lead-in, host pauses or dropped playback chunks.
    bool submit(){
        if(!pending.pixels)return true;
        if(!target->read(pending)){
            interrupted=L"Could not read the game picture";
            return false;
        }
        if(pending.pcm.empty())pending.pcm.resize(2*736); // Quit on the first field
        std::unique_lock guard(lock);
        // Give a slow first encoder open a bounded grace period. Once it is
        // running, preserve the completed prefix rather than blocking input.
        if(ready.size()>=queueLimit && fields<=queueLimit+2)
            wake.wait_for(guard,std::chrono::seconds(1),[this]{return done || ready.size()<queueLimit;});
        if(done)return false;
        if(ready.size()>=queueLimit){
            std::fprintf(stderr,"Recording queue full at frame %llu\n",(unsigned long long)fields);
            interrupted=L"Encoder fell behind";
            return false;
        }
        ready.push_back(std::move(pending));
        wake.notify_one();
        return true;
    }
    bool capture(SDL_Renderer* r,void (*draw)(int,int)){
        if(!submit())return false;
        {
            std::lock_guard guard(lock);
            if(!spare.empty()){
                pending=std::move(spare.back());
                spare.pop_back();
            }
        }
        if(!pending.pixels)pending.pixels.reset(new(std::nothrow) uint8_t[frameBytes]);
        if(!pending.pixels || !target->capture(r,draw,pending)){
            interrupted=L"Could not capture the game picture";
            return false;
        }
        ++fields;
        return true;
    }
};
std::unique_ptr<Take> take;

fs::path newClip(const std::string& output){
    fs::path folder=fs::absolute(fs::u8path(output)/"Recordings");
    fs::create_directories(folder);
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t stem[64];
    swprintf(stem,64,L"DarkSavior-%04u%02u%02u-%02u%02u%02u",now.wYear,now.wMonth,now.wDay,
             now.wHour,now.wMinute,now.wSecond);
    for(int i=0;i<100;++i){
        auto file=folder/(std::wstring(stem)+(i?L"-"+std::to_wstring(i):L"")+L".mp4");
        HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(h!=INVALID_HANDLE_VALUE){CloseHandle(h);return file;}
        if(GetLastError()!=ERROR_FILE_EXISTS)break;
    }
    return {};
}
} // namespace

bool finishing(){return take && !active;}

std::wstring toggle(SDL_Renderer* renderer,const std::string& output){
    if(active) {
        stop();
        return L"Finishing recording...";
    }
    if(take)return L"Still saving the previous recording";
    try {
        auto next=std::make_unique<Take>();
        next->target=std::make_unique<Target>();
        if(!next->target->open(renderer))return L"Recording unavailable on this renderer";
        next->path=newClip(output);
        if(next->path.empty())return L"Cannot write to the Recordings folder";
        try {
            next->worker=std::thread(&Take::encode,next.get());
        } catch(...) {
            std::error_code ec;
            fs::remove(next->path,ec);
            return L"Could not start the encoder";
        }
        std::fprintf(stderr,"Recording started at 1920x1080, 59.94 fps (%s)\n",
                     next->target->context?"D3D11":"SDL");
        take=std::move(next);
        active=true;
        return L"Recording started";
    } catch(...) {
        return L"Cannot start recording. Check the Recordings folder.";
    }
}

void audio(const int16_t* data,size_t count){
    if(!active || !take->pending.pixels)return;
    auto& pcm=take->pending.pcm;
    pcm.insert(pcm.end(),data,data+count);
}
void video(SDL_Renderer* renderer,void (*draw)(int,int)){
    if(active && !take->capture(renderer,draw))stop();
}
void stop(bool deviceLost){
    if(!active)return;
    active=false;
    if(deviceLost)take->interrupted=L"Graphics device reset";
    if(!take->interrupted && !take->done)take->submit();
    take->target.reset();
    {
        std::lock_guard guard(take->lock);
        take->closing=true;
    }
    take->wake.notify_one();
}
std::wstring poll(){
    if(!take || !take->done)return {};
    stop();
    auto result=std::move(take);
    result->worker.join();
    auto name=result->path.filename().wstring();
    std::fprintf(stderr,"Recording finished: %ls, %llu frames, status %08lx\n",
                 name.c_str(),(unsigned long long)result->written,(unsigned long)result->error);
    if(result->error==HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
        return L"Recording needs the Windows Media Feature Pack";
    if(FAILED(result->error))return L"Recording failed. Check the encoder and disk space.";
    if(result->interrupted)return std::wstring(result->interrupted)+(result->written?L". Saved a shorter clip.":L". No clip saved.");
    if(!result->written)return L"Recording cancelled";
    return L"Video saved to Recordings";
}
void shutdown(){
    if(!take)return;
    stop();
    // The host exits with _Exit. Finish the MP4 before sound_close returns.
    take->worker.join();
    std::fprintf(stderr,"Recording closed on exit: %llu frames, status %08lx\n",
                 (unsigned long long)take->written,(unsigned long)take->error);
    take.reset();
}

void indicator(SDL_Renderer* renderer,int w,int h){
    if(!active)return;
    const unsigned seconds=unsigned(take->fields*1001/60000);
    const int scale=std::clamp(std::min(w/640,h/480),1,4);
    const int x=w/scale-113;
    SDL_SetRenderScale(renderer,float(scale),float(scale));
    SDL_FRect bg{float(x),8,104,18};
    SDL_SetRenderDrawColor(renderer,10,19,34,255);
    SDL_RenderFillRect(renderer,&bg);
    SDL_FRect dot{float(x+5),14,6,6};
    SDL_SetRenderDrawColor(renderer,255,87,84,255);
    SDL_RenderFillRect(renderer,&dot);
    SDL_SetRenderDrawColor(renderer,255,244,220,255);
    SDL_RenderDebugTextFormat(renderer,float(x+16),13,"REC %02u:%02u",seconds/60,seconds%60);
    SDL_SetRenderScale(renderer,1,1);
}
} // namespace recording

// Builder only. Generate D3D11 bytecode once and embed it in the player.
// A restore can then create its device without parsing HLSL again.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <initializer_list>

static constexpr char source[]=
#include "gpu_shader.inc"
#include "hd2d_shader.inc"
;

int main(){
    auto dll=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto compile=dll ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(dll,"D3DCompile")) : nullptr;
    if(!compile){
        std::fprintf(stderr,"The Windows D3D compiler (d3dcompiler_47.dll) is required to build the GPU renderer.\n");
        return 1;
    }
    for(auto name:{"raster","composite","depthPass","compact","prepareScene","glowPass","focusPass","lightScene","scaleScene"}){
        Microsoft::WRL::ComPtr<ID3DBlob> code,errors;
        if(FAILED(compile(source,sizeof(source)-1,"DarkSavior",nullptr,nullptr,name,
                   "cs_5_0",D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors))){
            std::fprintf(stderr,"Cannot compile %s. %s\n",name,errors ? (char*)errors->GetBufferPointer() : "");
            return 1;
        }
        const auto* bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
        std::printf("alignas(4) constexpr unsigned char %sCode[]={\n",name);
        for(size_t i=0;i<code->GetBufferSize();++i)
            std::printf("%u,%s",unsigned(bytes[i]),(i&31)==31 ? "\n" : "");
        std::puts("};");
    }
    FreeLibrary(dll);
    return std::fflush(stdout)!=0 || std::ferror(stdout);
}

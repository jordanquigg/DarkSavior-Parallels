#pragma once
#include "resume.h"
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <vector>

// The format is for this Windows x64 runtime. Only guest values are written.
// Reconstruct callbacks, lookup tables, OS handles and containers locally.
namespace snapshot {
constexpr size_t limit=32*1024*1024;
inline void require(bool ok) {
    if (!ok) throw std::runtime_error("invalid or incompatible save state");
}
struct Archive {
    std::vector<uint8_t>& bytes;
    bool reading;
    size_t pos=0;
    size_t frame_offset=0; // Points to the width, height and pixel array in video().

    void block(void* p,size_t n) {
        require(pos<=limit && n<=limit-pos);
        if (!n) return;
        if (reading) {
            require(pos<=bytes.size() && n<=bytes.size()-pos);
            std::memcpy(p,bytes.data()+pos,n);
        } else {
            auto src=static_cast<const uint8_t*>(p);
            bytes.insert(bytes.end(),src,src+n);
        }
        pos+=n;
    }
    template<class T> void value(T& v) {
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        block(&v,sizeof v);
        if constexpr (std::is_same_v<T,bool>) require(bytes[pos-1]<2);
    }
    template<class... T> void operator()(T&... v) { (value(v),...); }
    template<class C> void count(C& v,size_t max) {
        uint32_t n=uint32_t(v.size());
        value(n);
        require(n<=max);
        if (reading) v.resize(n);
    }
    template<class C> void array(C& v,size_t max) {
        using T=typename C::value_type;
        static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
        count(v,max);
        block(v.data(),v.size()*sizeof(T));
    }
    template<class C> void queue(C& v,size_t max) {
        count(v,max);
        for (auto& elem:v) value(elem);
    }
};
void core(Archive&);
void machine(Archive&);
void bios(Archive&);
void mmio(Archive&);
void onchip(Archive&);
void scu(Archive&);
void scudsp(Archive&);
void smpc(Archive&);
void cdblock(Archive&);
void video(Archive&);
void vdp1(Archive&);
void vdp2(Archive&);
void sound(Archive&);
void scsp(Archive&);
void resume_video();
void restart_slave();
void cpu_stack(Archive&,int);
} // namespace snapshot

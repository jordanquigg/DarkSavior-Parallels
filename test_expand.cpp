// Differential test against the live SH-2 words from the supplied game.
#include "sh2.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <random>
#include <vector>

void ds_expand(SH2Context&);
void ds_fallback(SH2Context&, uint32_t);

int main() {
    // Disc sectors, legacy snapshots and the new writer have to agree
    // even with unaligned buffers, partial final groups and split reads.
    if(sh2_crc32(reinterpret_cast<const uint8_t*>("123456789"),9)!=0xcbf43926u)return 3;
    uint8_t bytes[4096+8];
    std::mt19937 checks(17);
    for(auto& v:bytes)v=uint8_t(checks());
    for(int i=0;i<256;++i){
        const auto p=bytes+(i&7);
        const unsigned n=i<32?i:(checks()%4097);
        const uint32_t seed=checks();
        uint32_t c=~seed;
        for(unsigned j=0;j<n;++j){
            c^=p[j];
            for(int b=0;b<8;++b)c=(c>>1)^((c&1)?0xedb88320u:0u);
        }
        const unsigned cut=checks()%(n+1);
        if(sh2_crc32(p,n,seed)!=~c || sh2_crc32(p+cut,n-cut,sh2_crc32(p,cut,seed))!=~c)return 3;
    }
    std::puts("CRC-32 matches the original for full and split reads.");
    std::ifstream input("build/modules/PROGRAM.002", std::ios::binary);
    std::vector<char> data((std::istreambuf_iterator<char>(input)), {});
    if (data.size() != 98304 || !sh2_mem_write(0x0600c000, data.data(), data.size())) return 2;
    // Don't activate any recompiled module. The reference runs the SH-2 entirely
    // through the instruction decoder, even for jumps into the unrolled copy.
    constexpr uint32_t src = 0x00200000, dst = 0x00220000;
    std::mt19937 random(81304);
    for (unsigned sample = 0; sample < 1024; ++sample) {
        std::vector<uint8_t> stream, plain;
        const unsigned count = sample < 32 ? sample : 32 + random() % 768;
        size_t flag = 0;
        for (unsigned i = 0; i <= count; ++i) {
            if (i % 8 == 0) {
                flag = stream.size();
                stream.push_back(0);
            }
            if (i == count) {
                stream.push_back(0);
                stream.push_back(random() % 16);
            } else if (!i || (random() % 4) == 0) {
                stream[flag] |= 1 << (i % 8);
                stream.push_back(uint8_t(random()));
                plain.push_back(stream.back());
            } else {
                unsigned distance = 1 + random() % std::min<size_t>(4095, plain.size());
                unsigned length = random() % 16;
                stream.push_back(uint8_t(distance));
                stream.push_back(uint8_t(((distance >> 8) << 4) | length));
                for (unsigned j = 0; j < length + 3; ++j) {
                    uint8_t b = plain[plain.size() - distance];
                    plain.push_back(b);
                }
            }
        }
        sh2_mem_write(src, stream.data(), stream.size());
        SH2Context a{};
        a.r[1] = src; a.r[2] = dst; a.r[8] = random(); a.pr = 0xfffffff0; a.budget = 100000;
        SH2Context b = a;
        for (int test = 0; test < 2; ++test) {
            std::memset(g_wram_l + (dst - src) - 1, 0xaa, plain.size() + 2);
            if (test) ds_expand(b);
            else ds_fallback(a, 0x0601B870);
            if (ld8(dst - 1) != 0xaa || ld8(dst + plain.size()) != 0xaa ||
                !std::equal(plain.begin(), plain.end(), g_wram_l + (dst - src))) {
                std::fprintf(stderr, "Output differs in sample %u, pass %d\n", sample, test);
                return 1;
            }
        }
        if (std::memcmp(&a, &b, sizeof a) || b.r[3] != plain.size() || b.pc != b.pr) {
            std::fprintf(stderr, "Registers or poll count differ in sample %u\n", sample);
            return 1;
        }
    }
    std::puts("1,024 streams matched the disc routine and expected bytes, registers and timing.");
}

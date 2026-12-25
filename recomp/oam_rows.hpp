#pragma once

#include <array>
#include <cstdint>

namespace rescreened {
inline constexpr int objWidths[16]={8,16,8,8,16,32,8,8,32,32,16,8,64,64,32,8};
inline constexpr int objHeights[16]={8,8,16,8,16,8,32,8,32,16,32,8,64,32,64,8};

struct OamSlots {
    std::array<uint32_t,4> words{};

    int takeLast() {
        for(int part=3;part>=0;--part) if(words[part]) {
            const int bit=31-__builtin_clz(words[part]);
            words[part]&=~(uint32_t{1}<<bit);
            return 32*part+bit;
        }
        return -1;
    }
};

class OamRows {
    std::array<OamSlots,192> rows{};
    const uint8_t* source=nullptr;
    uint64_t revision=0;

public:
    const OamSlots& forLine(const uint8_t* oam,uint64_t generation,int line) {
        if(oam!=source || generation!=revision) {
            source=oam;
            revision=generation;
            rows.fill({});
            for(unsigned slot=0;slot<128;++slot) {
                const auto* attr=oam+slot*8;
                const bool affine=attr[1]&1, doubled=attr[1]&2;
                if(!affine && doubled) continue;
                const int height=objHeights[(attr[1]>>6)|((attr[3]>>6)<<2)]<<(affine && doubled);
                const unsigned start=attr[0], end=start+height;
                const auto word=slot/32;
                const auto mask=uint32_t{1}<<(slot%32);
                for(unsigned y=start;y<end && y<rows.size();++y) rows[y].words[word]|=mask;
                for(unsigned y=256;y<end;++y) rows[y-256].words[word]|=mask;
            }
        }
        return rows[line];
    }
};
} // namespace rescreened

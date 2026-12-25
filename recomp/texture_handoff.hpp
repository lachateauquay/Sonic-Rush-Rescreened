#pragma once

#include <cstdint>

namespace rescreened {
struct SlotZeroUploads {
    uint64_t count=0;

    void remap(unsigned bank,uint8_t before,uint8_t next,unsigned owners) {
        if(bank==0 && before==0x83 && next==0x80 && owners==1)
            ++count;
    }
};

struct TextureHandoff {
    uint64_t lastUpload=0;
    bool hadBankA=false;

    // Preserve a submitted texture once per distinct bank A -> LCDC upload.
    // A competing slot zero owner or a cleared cache ends the handoff.
    bool retain(uint64_t generation,uint64_t upload,uint8_t a,uint8_t b,
                uint8_t c,uint8_t d,bool polygons) {
        const bool exclusive=(b&0x9f)!=0x83 && (c&0x9f)!=0x83 && (d&0x9f)!=0x83;
        const bool carry=generation && hadBankA && exclusive && upload!=lastUpload &&
                         a==0x80 && polygons;
        lastUpload=upload;
        hadBankA=carry || (exclusive && a==0x83);
        return carry;
    }
};
} // namespace rescreened

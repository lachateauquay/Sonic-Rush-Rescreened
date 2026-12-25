#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include "object_registry.hpp"

namespace objects {
// Plan on the inline producer, then execute the same list for this buffer.
// Commands only hold indices. No references to guest VRAM survive preparation.
struct Command {
    unsigned index;
    int tintFrom;
    unsigned written=0, inside=0;
    unsigned firstPart=0, partCount=0;
};

struct SpritePass {
    std::vector<Command> commands;
    std::vector<uint32_t> visibleParts;

    // A live child can reach the view before its parent's rest frame.
    // Cell extents already include affine double-size bounds.
    template<class Batch>
    void includeParts(const Batch& cells,int left,int top,int width,int height,
                      const int (&dx)[2],const int (&dy)[2]) {
        for(const auto& s:cells) {
            if(!s.decoration) continue;
            const int x=s.decorationX-left,y=s.decorationY-top;
            // A fast camera change may leave a submitted LCD cell inside
            // the view after its authored anchor exits. Keep the registry
            // responsible until neither projection intersects the view.
            const int px=s.x+dx[s.engine],py=s.y+dy[s.engine];
            if((x<width && x+s.w>0 && y<height && y+s.h>0) ||
               (px<width && px+s.w>0 && py<height && py+s.h>0))
                visibleParts.push_back(s.decoration);
        }
    }
    bool hasPart(uint32_t address) const {
        return std::binary_search(visibleParts.begin(),visibleParts.end(),address);
    }

    void finishParts() {
        std::sort(visibleParts.begin(),visibleParts.end());
        visibleParts.erase(std::unique(visibleParts.begin(),visibleParts.end()),visibleParts.end());
    }

    struct Claim {
        uint32_t owner=0;
        bool ambiguous=false, managed=false;
        void add(uint32_t address,bool draws) {
            if(owner && owner!=address) ambiguous=true;
            // Retain every claimant's draw intent, even across submissions.
            // Two native-only cells cannot cause a duplicate host draw.
            managed|=draws;
            owner=address;
        }
    };
    Claim claims[2][128]{};

    void begin() {
        commands.clear();
        visibleParts.clear();
        for(auto& engine:claims) for(auto& slot:engine) slot={};
    }

    // Identical placements one OAM period apart have the same low bits.
    // Only a cell intersecting the LCD can establish the slot's identity.
    template<class Cell,class Read>
    static bool matches(const Cell& s,Read read) {
        if(s.x>=256 || s.y>=192 || s.x+s.w<=0 || s.y+s.h<=0) return false;
        if(read(0)!=(s.oam[0]|(s.y&255)) || read(4)!=s.oam[2]) return false;
        const auto b=read(2);
        if(!(s.oam[0]&256)) return b==(s.oam[1]|(s.x&511));
        if((b&0xc1ff)!=(s.oam[1]|(s.x&511))) return false;
        // Matrix indices are allocated by the guest, coefficients identify
        // the transform. read() accepts an absolute matrix word via arg 2.
        for(int k=0;k<4;k++)
            if(read(32*((b>>9)&31)+8*k+6,true)!=s.oam[3+4*k]) return false;
        return true;
    }

    template<class Batch,class Read,class Managed>
    void collect(const Batch& batch, Read read, Managed draws) {
        // Match only slots on the cell's wrapped OAM row. The exact
        // comparison still checks shape, tile, transform and native bounds.
        int head[2][256], next[2][128];
        for(int e:{0,1}) {
            std::fill_n(head[e],256,-1);
            for(int n=127;n>=0;--n) {
                const auto row=read(e,8*n)&255;
                next[e][n]=head[e][row];
                head[e][row]=n;
            }
        }
        for(const auto& s:batch) {
            if(!s.decoration) continue;
            for(int n=head[s.engine][s.y&255];n>=0;n=next[s.engine][n]) {
                auto word=[&](int offset,bool absolute=false) {
                    return read(s.engine,absolute?offset:8*n+offset);
                };
                if(matches(s,word)) claims[s.engine][n].add(s.decoration,draws(s.decoration));
            }
        }
    }

    template<class Poses,class Draw>
    void draw(const Poses& poses, Draw submit) {
        for(auto& cmd:commands) {
            const auto& pose=poses[cmd.index];
            if(pose.source!=Source::Hidden) submit(cmd,pose);
        }
    }
};
}

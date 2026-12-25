#pragma once
#include <algorithm>
#include <array>

namespace desktop {
class Keyboard {
    enum Pad : unsigned {
        A=1, B=2, Select=4, Start=8, Right=16, Left=32, Up=64, Down=128,
        R=256, L=512, X=1024, Y=2048
    };
    struct Binding { unsigned key, button; };
    static constexpr Binding bindings[]={
        {'Z',A},{VK_SPACE,A},{'X',B},{VK_BACK,Select},{VK_RETURN,Start},{'P',Start},
        {VK_RIGHT,Right},{'L',Right},{VK_LEFT,Left},{'J',Left},
        {VK_UP,Up},{'I',Up},{VK_DOWN,Down},{'K',Down},
        {'W',R},{'V',R},{'Q',L},{'A',X},{'S',Y},{'C',Y},{VK_LSHIFT,Y},{VK_RSHIFT,Y}
    };
    std::array<bool,256> down{};
    unsigned pending=0;

    unsigned held() const {
        unsigned pad=0;
        for(const auto& binding:bindings) if(down[binding.key]) pad|=binding.button;
        return pad;
    }

public:
    bool key(unsigned key,bool pressed,bool repeat) {
        for(const auto& binding:bindings) {
            if(binding.key!=key) continue;
            if(!pressed) down[key]=false;
            else if(!repeat && !down[key]) {
                if(!(held()&binding.button)) pending|=binding.button;
                down[key]=true;
            }
            return true;
        }
        return false;
    }

    void clear() {
        down.fill(false);
        pending=0;
    }

    unsigned sample() {
        unsigned pad=held()|pending;
        pending=0;
        if((pad&(Left|Right))==(Left|Right)) pad&=~(Left|Right);
        if((pad&(Up|Down))==(Up|Down)) pad&=~(Up|Down);
        return pad;
    }
};

// A virtual stylus for the pipe. The guest still interprets the touch,
// including aiming, trick targets and its normal steering limits.
struct PipeKeyboard {
    int x=128,y=150;
    bool visible=false;

    unsigned touch(unsigned keys) {
        if(keys&241) visible=true;
        x=std::clamp(x+4*(int(bool(keys&16))-int(bool(keys&32))),0,255);
        y=std::clamp(y+4*(int(bool(keys&128))-int(bool(keys&64))),0,191);
        return (keys&1)?(1u<<28)|(unsigned(x)<<12)|(unsigned(y)<<20):0;
    }
};
}

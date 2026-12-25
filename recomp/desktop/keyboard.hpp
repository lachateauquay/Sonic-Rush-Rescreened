#pragma once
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
        {VK_RIGHT,Right},{'D',Right},{VK_LEFT,Left},{'A',Left},
        {VK_UP,Up},{'W',Up},{VK_DOWN,Down},{'S',Down},
        {'V',R},{'Q',L},{'E',X},{'C',Y},{VK_LSHIFT,Y},{VK_RSHIFT,Y}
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

// Merge both devices into one pipe stylus. Keyboard directions take
// priority on their axis while both devices share the action edge.
inline unsigned pipe_buttons(unsigned keyboard,unsigned controller) {
    constexpr unsigned horizontal=16|32, vertical=64|128;
    if(keyboard&horizontal) controller&=~horizontal;
    if(keyboard&vertical) controller&=~vertical;
    return controller|(keyboard&(horizontal|vertical|3));
}
}

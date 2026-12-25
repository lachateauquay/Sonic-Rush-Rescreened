#pragma once

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace special_stage {
constexpr unsigned Confirm=1, Cancel=2, Start=8, Right=16, Left=32, Up=64, Down=128, Aim=256;
constexpr unsigned Contact=1u<<28;

enum class Phase { Outside, Intro, Play, Paused };

struct Pad {
    unsigned buttons=0; // DS bits, with the right shoulder as Aim
    int x=0, y=0; // Signed axes in [-32767,32767], positive right/down
    bool connected=false;
    bool firstPress=false; // An event-based adapter observed a fresh first button down.
};

struct Steering {
    bool holdPosition=false;
    std::optional<int> pipeAngle; // Signed guest turn units, 65536 per revolution.
};

struct TargetRequest {
    bool scanCourse=false;
    uint32_t pinned=0;
};

struct Target {
    uint32_t id=0;
    int x=0,y=0;
    bool sequence=false;
};

inline unsigned touch(int x,int y) {
    return Contact|(unsigned(x)<<12)|(unsigned(y)<<20);
}

struct Stylus {
    int x=128,y=150;
    bool visible=false;

    void interrupt() {
        armed=false;
        visible=false;
        aiming=false;
        aimTouched=false;
        manualDrag=false;
        down=false;
        contact=false;
        rimHeld=false;
        targetTap=0;
        penFrames=0;
        centreFrames=0;
        filteredSteering=steering=0;
        positionActive=stickBlocked=false;
        motionDirection=0;
        positionAngle=lastAngle=0;
    }

    TargetRequest targetRequest(Pad pad) const {
        if(pad.buttons&Aim) return {};
        const bool fresh=(pad.buttons&(Confirm|Cancel)) && !down;
        return {fresh || targetTap!=0,fresh?0:targetTap};
    }

    unsigned guestKeys(Phase next,unsigned keys,Pad pad,bool independentCancel) {
        // Consume only the controller contribution. A B held while leaving
        // the course must release before it can act as a menu cancel.
        if(!pad.connected || !(pad.buttons&Cancel)) suppressCancel=false;
        else if(next==Phase::Play || phase==Phase::Play) suppressCancel=true;
        return suppressCancel && !independentCancel ? keys&~Cancel : keys;
    }

    unsigned update(Phase next,Pad pad,bool pointer,Target target={},Steering mode={}) {
        const unsigned point=sample(next,pad,pointer,target,mode);
        contact=point!=0;
        return point;
    }

private:
    unsigned sample(Phase next,Pad pad,bool pointer,Target target,Steering mode) {
        const bool transitioned=next!=phase;
        if(transitioned) {
            interrupt();
            x=128;
            y=150;
            phase=next;
        }
        if(!pad.connected || pointer || (next!=Phase::Intro && next!=Phase::Play)) {
            interrupt();
            return 0;
        }
        const bool aim=pad.buttons&Aim;
        const int dx=axis(pad.x,pad.buttons,Right,Left,aim?8192:5570);
        const int dy=axis(pad.y,pad.buttons,Down,Up,8192);
        const bool action=pad.buttons&(next==Phase::Play?(Confirm|Cancel):Confirm);
        if(!armed) {
            armed=!action && !aim && !dx && !dy;
            // An event-based frontend can identify a deliberate first press,
            // even when it has never received an idle sample from this pad.
            if(!pad.firstPress || transitioned) return 0;
            armed=true;
        }
        if(next==Phase::Intro) {
            if(action && !down) penFrames=3;
            down=action;
            return emit(128,96,false);
        }

        const bool releaseSteering=aim && !aiming && contact;
        if(!aim && aiming) {
            penFrames=0;
            if(aimTouched) centreFrames=12;
            aimTouched=false;
        }
        if(aim && !aiming) {
            x=128;
            y=150;
        }
        aiming=aim;
        visible=aim;
        if(aim) {
            rimHeld=false;
            filteredSteering=steering=0;
            x=std::clamp(x+speed(dx),0,255);
            y=std::clamp(y+speed(dy),0,191);
            centreFrames=0;
        }
        const bool fresh=action && !down;
        down=action;
        if(targetTap && (aim || targetTap!=target.id || fresh)) {
            targetTap=0;
            penFrames=0;
        }
        if(fresh && !aim && target.id) {
            targetTap=target.id;
            penFrames=3;
            if(contact) return 0;
        } else if(fresh && aim) {
            penFrames=3;
            manualDrag=(pad.buttons&(Confirm|Cancel))==Confirm;
        }
        if(!aim || (pad.buttons&(Confirm|Cancel))!=Confirm) manualDrag=false;
        if(targetTap) {
            // A course attack reads a stylus press edge. Follow the same
            // object through the lift, then let the guest commit the hit.
            // Trick input samples held contact and may need several polls.
            if(!target.sequence) penFrames=1;
            const auto point=emit(target.x,target.y,false);
            if(!penFrames) targetTap=0;
            return point;
        }
        if(!aim && target.sequence) {
            rimHeld=false;
            filteredSteering=steering=0;
            centreFrames=0;
            penFrames=0;
            positionActive=false;
            motionDirection=0;
            return 0;
        }
        // A fresh manual tap needs a pen-up sample if steering owned the pen.
        if(releaseSteering) return 0;
        if(aim) {
            const auto point=emit(x,y,manualDrag);
            aimTouched|=point!=0;
            return point;
        }

        const bool digitalSide=(pad.buttons&(Left|Right))!=0;
        // A simultaneous stick deflection cannot take over from the D-pad
        // until it has passed through neutral.
        const int rawStick=axis(pad.x,0,Right,Left,5570);
        if(digitalSide || !rawStick) stickBlocked=rawStick!=0;
        // The deliberate up-and-side chord still reaches the jump rim.
        // Keep the ordinary angle as the destination for landing.
        const bool wasRim=rimHeld;
        const int rimThreshold=wasRim?13107:17039;
        const bool up=(pad.buttons&(Up|Down)) ? dy<0 : pad.y < -rimThreshold;
        rimHeld=up && dx && (digitalSide || (!stickBlocked && std::abs(pad.x)>rimThreshold));
        const int analog=smoothSteering(digitalSide || rimHeld || stickBlocked?0:rawStick);
        const double deflection=analog/32767.0;
        const double response=deflection*(0.42+0.58*std::abs(deflection));
        constexpr double limit=1.0827;
        auto attained=[&] {
            return mode.pipeAngle ? std::clamp(*mode.pipeAngle*(6.283185307179586/65536),-limit,limit)
                                  : lastAngle;
        };
        if(rimHeld) {
            if(!positionActive && (digitalSide || mode.holdPosition)) {
                positionActive=true;
                positionAngle=attained();
            }
            motionDirection=0;
            centreFrames=96;
            return touch(128+(dx<0?-96:96),8);
        }

        double angle=limit*response;
        bool moving=analog!=0;
        if(digitalSide || mode.holdPosition || stickBlocked || (positionActive && !analog)) {
            const double rate=digitalSide ? dx/32767.0 : mode.holdPosition?response:0;
            const int direction=(rate>0)-(rate<0);
            if(direction) {
                if(!positionActive || (!wasRim && motionDirection!=direction && mode.pipeAngle))
                    positionAngle=attained();
                positionActive=true;
                constexpr double radiansPerFrame=0.05236; // Three degrees at full input.
                positionAngle=std::clamp(positionAngle+radiansPerFrame*rate,-limit,limit);
            }
            // On release the guest finishes the last commanded step.
            motionDirection=direction;
            angle=positionActive?positionAngle:0;
            moving=direction!=0;
        } else {
            positionActive=false;
            motionDirection=0;
        }
        lastAngle=angle;
        // Keep the target through landing and give the guest time to settle
        // before lifting. The guest latches its last ordinary steering angle.
        if(moving) centreFrames=std::max(12,centreFrames-1);
        if(!centreFrames) return 0;
        if(!moving) --centreFrames;
        if(!angle) return touch(128,170);
        return touch(128+int(std::lround(143*std::sin(angle))),
                     45+int(std::lround(143*std::cos(angle))));
    }

    Phase phase=Phase::Outside;
    bool armed=false, aiming=false, aimTouched=false, manualDrag=false, down=false;
    bool contact=false, rimHeld=false, suppressCancel=false;
    uint32_t targetTap=0;
    int penFrames=0, centreFrames=0;
    int filteredSteering=0, steering=0;
    bool positionActive=false, stickBlocked=false;
    int motionDirection=0;
    double positionAngle=0, lastAngle=0;

    int smoothSteering(int target) {
        // A released stick must centre immediately. Let a deliberate
        // reversal reach the guest in this poll as well.
        if(!target || (filteredSteering && (target<0)!=(filteredSteering<0)))
            return filteredSteering=steering=target;

        const int delta=target-filteredSteering;
        const int magnitude=std::abs(delta);
        const int gain=magnitude>=8192?3:magnitude>=2048?2:1;
        filteredSteering+=magnitude<4?delta:delta*gain/4;
        // Hold small changes before converting to integer stylus pixels.
        constexpr int hold=256;
        if(std::abs(target)==32767 && std::abs(target-filteredSteering)<=hold)
            return filteredSteering=steering=target;
        if(std::abs(filteredSteering-steering)>hold) steering=filteredSteering;
        return steering;
    }

    static int axis(int value,unsigned buttons,unsigned positive,unsigned negative,int dead) {
        if(buttons&(positive|negative))
            return 32767*(int(bool(buttons&positive))-int(bool(buttons&negative)));
        constexpr int full=31128;
        value=std::clamp(value,-full,full);
        const int magnitude=std::abs(value);
        return magnitude<=dead ? 0 : (value<0?-1:1)*(magnitude-dead)*32767/(full-dead);
    }

    static int speed(int value) {
        return value ? (value<0?-1:1)*(1+5*std::abs(value)/32767) : 0;
    }

    unsigned emit(int tx,int ty,bool held) {
        if(!penFrames && !held) return 0;
        if(penFrames) --penFrames;
        return touch(tx,ty);
    }
};

// Paint only input feedback, in DS coordinates centred in the wider canvas.
inline void draw_cursor(uint32_t* pixels,int width,int x,int y) {
    x+=(width-256)/2;
    for(int dy=-4;dy<=4;++dy) for(int dx=-4;dx<=4;++dx) {
        const int distance=std::abs(dx)+std::abs(dy);
        if((distance==3 || distance==4) && unsigned(x+dx)<unsigned(width) && unsigned(y+dy)<192)
            pixels[(y+dy)*width+x+dx]=distance==3?0xffffffff:0xff000000;
    }
}
}

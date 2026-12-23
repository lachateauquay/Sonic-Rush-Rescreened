"""Compile and exercise the production presentation registry without a ROM."""
import subprocess
import tempfile
from pathlib import Path

source = r"""
#include "recomp/sprite_pass.hpp"
#include "recomp/scenery.hpp"
#include "recomp/viewport.hpp"
#include "recomp/framing.hpp"
#include <cassert>

using namespace objects;
struct Placement {
    bool object;
    unsigned image, offset;
    int x,y;
    uint16_t frame;
    Oscillator motion{};
    uint16_t passed=9;
    struct Step {unsigned until; uint16_t frame;};
    Step activation[2]={{4,6},{8,7}};
};
int main() {
    struct Bounds { int x=-8, y=-16, w=16, h=16; };
    // Narrowing from 2x to 1x must not retire an unloaded fish above
    // the visible strip, or a reversal recreates it at its authored Y.
    for(int width:{256,341}) {
        ViewBounds tight{500-width/2,404,width,192};
        constexpr int rows=WorldViewport::maxHeight;
        const int limit=StageFraming::maxBias(rows);
        auto keep=tight.zoomEnvelope(WorldViewport::maxWidth,rows,0,limit);
        Bounds art{};
        assert(!tight.intersects(500,360,art) && !tight.intersects(500,385,art));
        assert(keep.intersects(500,360,art) && keep.intersects(500,385,art));
        assert(!keep.intersects(500,232,art) && !keep.intersects(500,784,art));
        // Water Palace Act 1, tick 1214. Both the authored point and the
        // released fish are above a centered 384-row rectangle.
        ViewBounds narrow{3766-width/2,2370,width,192};
        auto area=narrow.zoomEnvelope(WorldViewport::maxWidth,rows,0,limit);
        // At 1216 the view is wide again but the bias is still settling.
        ViewBounds wide{3510,2281,512,384};
        assert(wide.zoomEnvelope(WorldViewport::maxWidth,rows,0,limit).intersects(3549,2267,art));
        for(int bias:{-limit,0,limit}) {
            wide.top=2281-bias;
            assert(wide.zoomEnvelope(WorldViewport::maxWidth,rows,bias,limit).top==2205);
        }
        assert(area.intersects(3557,2267,art) && area.intersects(3820,2248,art));
    }
    // USA fountain and neon ball. Only the animated frame reaches the view.
    for(int width:{480,640}) {
        ViewBounds view{0,0,width,360};
        auto edge=[&](int anchor,Bounds rest,Bounds step) {
            assert(!view.intersects(anchor,80,rest));
            assert(scenery::differentBounds(rest,step));
            assert(view.intersects(anchor,80,step));
            assert(!view.intersects(width-step.x,80,step));
        };
        edge(width+24,{-24,-32,64,32},{-32,-32,64,32});
        edge(width+12,{-12,-20,32,40},{-20,-20,40,48});

        Registry walls;
        SpritePass pass;
        const std::vector<Placement> wall{{true,0x77,8,1000,80,1}};
        struct Part { int engine,x,y,w,h,decorationX,decorationY; uint32_t decoration; };
        const int zero[2]{};
        for(unsigned tick=0;tick<6;++tick) {
            // Preview, live, overhanging live child, impact, exit and reverse.
            const int anchors[]={width-8,width-8,width+16,width+16,width+40,width-8};
            const int x=anchors[tick];
            view.left=1000-x;
            walls.begin({0,0x1000,0x2000},tick,wall);
            pass.begin();
            SpriteFacts facts;
            if(tick>=1 && tick<=3) {
                facts.live=0;
                pass.includeParts(std::vector<Part>{{0,x-24,80,32,16,976,80,0x1008}},
                                  view.left,0,width,360,zero,zero);
            }
            facts.broken=tick==3;
            const bool visible=view.intersects(1000,80,Bounds{-8,0,16,16}) || pass.hasPart(0x1008);
            auto pose=walls.resolveSprite(0,wall[0],visible,facts);
            if(pose.owned()) pass.commands.push_back({0,0});
            int draws=0;
            pass.draw(std::vector<Pose>{pose},[&](auto&,const Pose& item) {
                ++draws;
                assert(item.source==(tick==0?Source::Map:Source::Task));
            });
            assert(draws==(tick<3?1:0));
        }
    }
    scenery::FishPose fish{10,20,0,10*256,20*256,96,-64,20,4};
    fish.advance(24,20,false,0);
    assert(fish.x==11 && fish.y==20 && fish.phase==2);
    fish.advance(24,20,false,0);
    assert(fish.fx==11*256+128);
    fish.advance(40,20,true,0);
    assert(fish.x>11);
    Registry birds;
    std::vector<Placement> pair{{false,0x38,8,10,40,1},{false,0x39,12,26,40,1}};
    birds.begin({0,100,200},50,pair);
    Bounds frames[8];
    auto fly=[&](unsigned index,BirdFlight sample={}) {
        return birds.fly(index,pair[index],sample,{0,0,100,100},frames);
    };
    assert(fly(0,{208,50,10*256,40*256,-440,-568,2}).x==10);
    assert(fly(1,{212,50,26*256,40*256,440,-568,2}).x==26);
    birds.begin({0,100,200},51,pair);
    assert(fly(0,{208,51,10*256,40*256,-440,-568,2}).x==8 && fly(0).y==37 && fly(1).x==27);
    birds.begin({0,100,200},51,pair,true);
    assert(fly(0).x==8);
    birds.begin({0,100,200},72,pair);
    assert(!fly(0).owned() && !fly(1).owned());
    assert(birds.resolveSprite(0,pair[0],true,{}).source==Source::Hidden);
    birds.begin({0,100,200},2,pair);
    assert(!fly(0).owned());
    // Clip against animated bounds, even if the anchor is outside. A
    // paused zoom must not retire the flight. Reversing after exit cannot
    // recreate it, and a live seed must belong to the same map placement.
    assert(!fly(1,{208,2,0,0,0,0,0}).owned());
    frames[6]={-1,-4,25,4};
    assert(fly(0,{208,2,-10*256,40*256,-384,-576,0}).owned());
    birds.begin({0,100,200},3,pair);
    assert(fly(0).owned() && birds.departing(208));
    birds.begin({0,100,200},3,pair,true);
    assert(!birds.fly(0,pair[0],{},{500,500,100,100},frames).owned());
    birds.begin({0,100,200},4,pair);
    assert(!birds.fly(0,pair[0],{},{500,500,100,100},frames).owned());
    assert(birds.departing(208));
    birds.begin({0,100,200},5,pair);
    assert(fly(0).owned());
    birds.begin({0,100,200},14,pair);
    assert(!birds.fly(0,pair[0],{},{500,500,100,100},frames).owned());
    assert(!fly(0).owned() && !birds.departing(208));
    assert(fly(1,{212,14,0,0,0,0,0}).owned());
    birds.begin({0,101,300},15,pair);
    assert(!birds.departing(212));
    SharedCycle sheet, slope;
    assert(sheet.sample(40,24,~0u)==16);
    assert(sheet.sample(43,24,11)==11);
    assert(sheet.sample(44,24,~0u)==12);
    assert(sheet.sample(44,24,~0u)==12);
    assert(sheet.sample(56,24,~0u)==0);
    assert(slope.sample(56,24,~0u)==8);
    assert(sheet.sample(57,24,9)==9);
    assert(sheet.sample(58,24,24)==10);
    {
        // USA replacement on the retirement tick. The actor changes, but
        // presentation must not snap to its map origin or advance on pause.
        for(auto delta:{-59,33,54,58,59}) {
            Approach reset;
            assert(!reset.follow(1,4387,9874,1794,10171,1778,true));
            for(int i=0;i<=10;++i) {
                const int x=9874+delta-i;
                const int old=reset.x;
                const bool active=reset.follow(2,4388+i,x,1792,10171,1778,true);
                assert(active==(i<10));
                assert(reset.x-old<=7 && old-reset.x<=7);
                const int paused=reset.x;
                reset.follow(2,4388+i,x,1792,10171,1778,true);
                assert(reset.x==paused);
            }
            assert(reset.x==9874+delta-10);
            assert(!reset.follow(3,4399,10080,1792,10171,1778,true));
            assert(reset.x==10080);
            reset.leave(false);
            assert(!reset.follow(4,4400,9874,1792,10171,1778,true));
            assert(!reset.follow(5,4401,9928,1792,10171,1778,false));
        }
        Approach patrol;
        assert(!patrol.tracked);
        patrol.observe(14,28);
        patrol.observe(16,25);
        std::vector<Placement::Step> poses{{3,1},{5,2},{8,3},{10,4}};
        patrol.seed=2;
        patrol.sampled=30;
        assert(patrol.frame(poses,30,9)==1 && patrol.frame(poses,31,9)==2);
        patrol.turned=true;
        assert(patrol.frame(poses,31,9)==4 && patrol.frame(poses,33,9)==3);
        assert(fixedFixture(103,6) && !fixedFixture(103,7));
        assert(!fixedFixture(93) && !fixedFixture(146));
        assert(approachOnly(142) && !approachOnly(146));
        patrol.leave(true);
        assert(patrol.tracked && patrol.x==16 && patrol.y==25);
        patrol.leave(false);
        assert(!patrol.tracked);
        assert(approachOnly(0) && approachOnly(18) && approachOnly(109));
        assert(!approachOnly(19) && !approachOnly(104) && approachOnly(5));
        // Ordinary rope, rocket, cannon, catapult, saucer and parachute
        // previews must not reappear while the active task owns the event.
        for(unsigned type:{0x58u,0x93u,0x95u,0xa7u,0xb3u,0xb4u}) {
            assert(approachOnly(type) && family(true,type)!=Family::Swing);
            Registry rides;
            std::vector<Placement> ride{{true,type,4,50,90,5}};
            for(unsigned t=1;t<=60;++t) {
                rides.begin({0,100,0},t,ride);
                assert(rides.previewUntilClaim(0,t>1 && t<60)==(t<=2 || t==60));
                assert(!rides.returningVine() && !rides.heldGrip());
            }
        }
        for(unsigned type:{0x96u,0xa8u,0xaeu,0xbdu})
            assert(!approachOnly(type) && family(true,type)!=Family::Swing);
        Registry mines;
        std::vector<Placement> mine{{true,0x7f,4,50,90,5}};
        mines.begin({2,100,0},10,mine);
        assert(!mines.spentMine(0,true,false));
        mines.begin({2,100,0},11,mine);
        assert(mines.spentMine(0,true,true));
        mines.begin({2,100,0},12,mine);
        assert(mines.spentMine(0,false,false));
        mines.begin({2,100,0},12,mine);
        assert(mines.spentMine(0,true,false));
        mines.begin({2,100,0},13,mine);
        assert(!mines.spentMine(0,true,false));
        assert(mines.spentMine(0,true,true));
        mines.begin({2,200,0},14,mine);
        assert(!mines.spentMine(0,false,false));
        assert(mines.spentMine(0,true,true));
        mines.begin({2,200,0},58,mine);
        assert(mines.spentMine(0,false,false,false));
        mines.begin({2,200,0},59,mine);
        assert(mines.spentMine(0,false,false,true));
        mines.begin({2,200,0},103,mine);
        assert(mines.spentMine(0,false,false,false));
        mines.begin({2,200,0},104,mine);
        assert(!mines.spentMine(0,false,false,false));
        assert(mines.previewUntilClaim(0,false));
        Registry enemies;
        std::vector<Placement> actors{{true,0,4,50,90,5}};
        enemies.begin({0,100,0},10,actors);
        assert(enemies.previewUntilClaim(0,false));
        enemies.begin({0,100,0},11,actors);
        assert(enemies.previewUntilClaim(0,true));
        enemies.approach(0).observe(60,95);
        for(unsigned tick=12;tick<60;++tick) {
            enemies.begin({0,100,0},tick,actors);
            assert(!enemies.previewUntilClaim(0,true)); // destroyed, byte still claimed
        }
        assert(enemies.approach(0).tracked);
        enemies.begin({0,200,0},60,actors);
        assert(!enemies.approach(0).tracked);
        assert(!enemies.previewUntilClaim(0,true));
        Registry shafts;
        std::vector<Placement> map{{false,0x4d,4,50,90,5},{false,0x4e,8,50,138,6}};
        shafts.begin({2,0,100},10,map);
        assert(shafts.previewUntilClaim(0,false));
        assert(!shafts.previewUntilClaim(1,true));
        shafts.begin({2,0,100},11,map);
        assert(shafts.previewUntilClaim(0,true));
        shafts.begin({2,0,100},11,map,true);
        assert(shafts.previewUntilClaim(0,true));
        shafts.begin({2,0,100},12,map);
        assert(!shafts.previewUntilClaim(0,true));
        assert(shafts.previewUntilClaim(0,false));
        shafts.begin({2,0,200},13,map);
        assert(!shafts.previewUntilClaim(0,true));
    }
    assert(family(true,0x44)==Family::Spring);
    for(unsigned kind:{0x42,0x44,0xf1,0x9d}) {
        assert(family(false,kind)==Family::Water);
        Registry water;
        std::vector<Placement> map{{false,kind,4,50,90,5}};
        water.begin({2,0,100},10,map,false);
        SpriteFacts facts;
        facts.elapsed=4;
        auto pose=water.resolveSprite(0,map[0],true,facts);
        assert(pose.frame==7 && pose.x==50 && pose.y==90 && pose.address==104);
    }
    struct Cell {
        int engine,x,y,w=32,h=16;
        unsigned decoration;
        uint16_t oam[16]{};
    };
    static_assert(specialAvailable(0,0) && specialAvailable(0,3));
    static_assert(!specialAvailable(1,0) && !specialAvailable(0,1));
    static_assert(!specialAvailable(0,2) && !specialAvailable(0,4));
    static_assert(!approachOnly(0x79) && approachOnly(0x78));
    static_assert(retiringEnemy(0x145,5,0));
    static_assert(!retiringEnemy(0x141,5,0));
    static_assert(!retiringEnemy(0x145,5,16));
    static_assert(!retiringEnemy(0x145,0x25,0));
    SpritePass pass;
    struct Part { int decorationX,decorationY,w,h; unsigned decoration; int engine=0,x=-256,y=0; };
    const int dx[2]={0,109},dy[2]={0,147};
    for(int width:{256,448,597,683}) {
        std::vector<Part> parts{{width+9,20,64,16,1},{width+10,20,64,16,2},
                                {-54,20,64,16,3},{-53,20,64,16,4},
                                {10,355,16,64,5},{10,356,16,64,6}};
        parts.push_back({width+30,20,64,32,7,1,width-123,112});
        parts.push_back({width+30,20,64,32,8,1,width-109,112});
        pass.includeParts(parts,10,20,width,336,dx,dy);
        assert(pass.hasPart(7) && !pass.hasPart(8));
        assert(pass.hasPart(1) && !pass.hasPart(2));
        assert(!pass.hasPart(3) && pass.hasPart(4));
        assert(pass.hasPart(5) && !pass.hasPart(6));
        pass.begin();
        assert(!pass.hasPart(1));
    }
    uint16_t oam[512]{};
    auto read=[&](int engine,unsigned offset) {return engine?0xffff:oam[offset/2];};
    Cell ledge{0,-5,33,32,16,0x2000};
    ledge.oam[0]=0x4000;
    ledge.oam[1]=0x8000;
    ledge.oam[2]=0x1234;
    oam[0]=0x4021; oam[1]=0x81fb; oam[2]=0x1234;
    auto submit=[&](Cell cell){
        pass.collect(std::vector<Cell>{cell},read,[&](uint32_t address){return address==ledge.decoration;});
    };
    auto wrapped=ledge;
    wrapped.y=-192;
    oam[0]=0x4040;
    submit(wrapped);
    assert(!pass.claims[0][0].owner);
    auto direct=wrapped;
    direct.y+=256;
    ++direct.decoration;
    submit(direct);
    submit(wrapped);
    assert(pass.claims[0][0].owner==direct.decoration && !pass.claims[0][0].ambiguous);
    pass.begin();
    oam[0]=0x4021;
    auto current=ledge;
    current.x++;
    submit(current);
    assert(!pass.claims[0][0].owner);
    submit(ledge);
    assert(pass.claims[0][0].owner==ledge.decoration);
    submit(ledge);
    assert(!pass.claims[0][0].ambiguous);
    auto other=ledge;
    other.decoration++;
    submit(other);
    assert(pass.claims[0][0].ambiguous && pass.claims[0][0].managed);
    pass.begin();
    submit(other);
    auto third=other;
    ++third.decoration;
    submit(third);
    assert(pass.claims[0][0].ambiguous && !pass.claims[0][0].managed);
    submit(ledge);
    assert(pass.claims[0][0].ambiguous && pass.claims[0][0].managed);
    pass.begin();
    other.x+=512;
    submit(other);
    other=ledge;
    other.oam[1]^=0x1000;
    submit(other);
    other=ledge;
    other.oam[0]^=0x4000;
    submit(other);
    assert(!pass.claims[0][0].owner);
    ledge.oam[0]=0x4100; oam[0]=0x4121;
    oam[1]|=0x200;
    ledge.oam[3]=256;
    submit(ledge);
    assert(!pass.claims[0][0].owner);
    oam[19]=256;
    submit(ledge);
    assert(pass.claims[0][0].owner==ledge.decoration);
    std::vector<Pose> list{{Source::Task,1},{Source::Hidden,2},{Source::Map,3}};
    pass.commands={{2,0},{1,0},{0,0}};
    unsigned order=0;
    pass.draw(list,[&](auto&,const auto& pose){order=order*10+pose.address;});
    assert(order==31);
    pass.begin();
    assert(pass.commands.empty() && !pass.claims[0][0].owner);

    const std::vector<Placement> catalog{
        {true,0x51,8,100,60,4}, {false,0x34,8,200,80,7},
        {true,0x51,20,300,90,4}, {true,0x31,32,40,50,2}
    };
    Registry registry;
    Maps maps{0,0x1000,0x2000};
    registry.begin(maps,10,catalog);
    Task task{};
    int reads=0;
    auto sample=[&](unsigned i,bool visible=true) {
        return registry.resolve(i,catalog[i],visible,[&](Family family,uint32_t address) {
            ++reads;
            assert(family==(i==1?Family::Vine:Family::Ledge));
            assert(address==(i==1?maps.decorations:maps.events)+catalog[i].offset);
            return task;
        });
    };
    assert(!sample(3).owned() && !reads);
    assert(sample(0).source==Source::Map);
    assert(sample(1).address!=sample(0).address);
    task={true,true,178};
    Pose front=sample(0,false);
    assert(front.y==178 && front.source==Source::Task);
    auto vine=sample(1);
    assert(vine.x==200 && vine.y==80 && vine.frame==7);
    task={};
    registry.begin(maps,11,catalog);
    Pose back=sample(0);
    assert(back.source==Source::Hidden && front.y==178);
    assert(sample(2).source==Source::Map);
    registry.begin(maps,11,catalog); // repeated presentation while paused
    assert(sample(0).source==Source::Hidden);
    sample(0,false);
    assert(sample(0).source==Source::Hidden);
    registry.begin(maps,12,catalog,true);
    sample(0,false);
    assert(sample(0).source==Source::Hidden);
    registry.begin(maps,13,catalog);
    sample(0,false);
    assert(sample(0).source==Source::Map);

    auto drop=[&] {
        task={true,true,123};
        sample(0);
        task={};
        assert(sample(0).source==Source::Hidden);
    };
    drop();
    task={true,false,60};
    assert(sample(0).source==Source::Task);
    task={};
    assert(sample(0).source==Source::Map);
    drop();
    registry.begin(maps,1,catalog);
    assert(sample(0).source==Source::Map);
    drop();
    maps.stage++;
    registry.begin(maps,2,catalog);
    assert(sample(0).source==Source::Map);
    drop();
    maps.events+=256;
    registry.begin(maps,3,catalog);
    assert(sample(0).source==Source::Map);
    drop();
    registry.reset();
    registry.begin(maps,4,catalog);
    assert(sample(0).source==Source::Map);
    maps.decorations=0;
    registry.begin(maps,5,catalog);
    assert(!sample(1).owned());

    maps.decorations=0x2000;
    for(unsigned id:{0x5c,0xdc,0x5f,0xdf,0x43,0x4c,0x4d,0x6e,0x77,0x30,0x31,0x7a,0x54,0x76,0x6f,0x38}) {
        const std::vector<Placement> one{{id!=0x38,id,12,100,80,3}};
        registry.reset();
        unsigned tick=0;
        auto draw=[&](SpriteFacts f={},bool visible=true) {
            registry.begin(maps,++tick,one);
            return registry.resolveSprite(0,one.front(),visible,f);
        };
        assert(draw().source==Source::Map);
        SpriteFacts f;
        f.live=4;
        assert(draw(f).cells==4);
        auto trailing=draw();
        assert(trailing.source==Source::Map);
        assert((trailing.cache==Cache::Reuse)==(id==0x4d || id==0x31 || id==0x6e));
        assert(!draw({},false).owned());
        assert(draw().cache==Cache::None);
        f={};
        if(id==0x7a) {
            f.attached=true;
            assert(draw(f).source==Source::Hidden);
            f.attached=false;
            assert(draw(f).source==Source::Hidden);
            assert(draw(f).source==Source::Hidden);
            assert(draw(f).source==Source::Hidden && registry.returningVine());
            f.attached=true;
            assert(draw(f).source==Source::Hidden && !registry.returningVine());
            for(int n=0;n<24;++n) assert(draw().source==Source::Hidden && registry.returningVine());
            registry.begin(maps,tick,one,true);
            registry.resolveSprite(0,one.front(),false,{});
            assert(registry.returningVine());
            assert(draw(f).source==Source::Hidden && !registry.returningVine());
            assert(draw(f).source==Source::Hidden);
            for(int n=0;n<45;++n) assert(draw().source==Source::Hidden);
            assert(registry.heldGrip() && !registry.queuedGrip());
            assert(draw().source==Source::Map && !registry.returningVine());
            assert(draw(f).source==Source::Hidden);
            draw(f,false);
            draw({},false);
            for(int n=1;n<45;++n) assert(draw().source==Source::Hidden);
            assert(draw().source==Source::Map && !registry.returningVine());
            f={};
            f.submitted=true;
            assert(draw(f).source==Source::Hidden);
            assert(draw().source==Source::Map);
        }
        if(id==0x6e || id==0x77) {
            f.passed=true;
            f.elapsed=4;
            assert(draw(f).frame==7);
            f.elapsed=8;
            assert(draw(f).frame==(id==0x6e?9:3));
        }
        if(id==0x77 || id==0x54 || id==0x76 || id==0x6f || id==0x38) {
            f.broken=true;
            assert(draw(f).source==Source::Hidden);
            assert(draw().source==Source::Hidden);
            registry.begin(maps,tick,one,true);
            registry.resolveSprite(0,one.front(),false,{});
            assert(draw().source==Source::Hidden);
            draw({},false);
            if(id!=0x38) {
                SpriteFacts replacement;
                replacement.live=2;
                for(int t=0;t<60;++t) assert(draw(replacement).source==Source::Hidden);
                // Visibility alone must not expire the hold, even beyond 45 ticks.
                assert(draw().source==Source::Hidden);
                draw({},false);
            }
            assert(draw().source==Source::Map);
            // The allocator may reuse an address in a new act.
            assert(draw(f).source==Source::Hidden);
            Maps nextAct{maps.stage+1,maps.events,maps.decorations};
            assert(registry.begin(nextAct,tick,one));
            assert(registry.resolveSprite(0,one.front(),true,{}).source==Source::Map);
        }
        f={};
        f.missing=true;
        assert(draw(f).source==Source::Hidden);
        assert(draw().source==Source::Map);
        f.live=5;
        assert(draw(f).cells==5);
        f.broken=true;
        assert(draw(f).source==Source::Hidden);
        f.broken=f.missing=false;
        if(id==0x77 || id==0x54 || id==0x76 || id==0x6f) {
            assert(draw(f).source==Source::Hidden);
            f.nearPlayer=true;
        }
        assert(draw(f).cells==5);
    }
    for(uint8_t speed:{3,4,5}) {
        Oscillator custom{10,0,10,0,255,speed};
        assert(custom.angle(0)==1020);
        assert(custom.angle(2)==unsigned(speed*2-4));
        assert(custom.angle(1024)==1020);
    }
    assert(family(true,0xb1)==Family::Spike && family(true,0xb2)==Family::Spike);
    assert(family(true,0x54)==Family::Crumble && family(true,0x52)==Family::Ledge);
    const Oscillator wave{52,-40,52,0,184};
    assert(wave.x(8768,-4096)==8768 && wave.x(8768,4096)==8872);
    assert(wave.x(8768,-1)==8819 && wave.y(1844,1234)==1804);
    const std::vector<Placement> moving{{true,0x52,8,100,60,4,wave}};
    registry.begin(maps,6,moving);
    for(bool active:{false,true,false}) {
        auto pose=registry.resolve(0,moving[0],false,[&](Family kind,uint32_t address){
            assert(kind==Family::Moving && address==maps.events+8);
            return Task{active,false,62,140};
        });
        assert(pose.source==(active?Source::Task:Source::Map));
        assert(pose.x==140 && pose.y==62);
    }
}
"""

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "registry.exe"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-x", "c++", "-", "-o", exe], input=source, text=True, check=True)
    subprocess.run([exe], check=True, timeout=10)

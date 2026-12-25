#pragma once
#include "rom_symbols.hpp"
#include "boss_story_probe.hpp"
// Isolated tests redirect the USA story entry once. Campaign tests observe
// the natural stage order and change controller recordings at transitions.
struct Scenario {
    int id = 0, exercise = 0, age = 0, previous = -1, origin = -1;
    bool ascent = false, sweep = false;
    bool switchProbe = false, debugGoals = false;
    int debugFirst = 0;
    bool entered = false, quotaSet = false;
    bool blaze() const { return id > 32 && id <= 63; }
    bool extra() const { return id == 64; }
    std::vector<uint16_t> pad;
    int zone() const { return extra() ? 8 : ((id - 1) & 31) / 4; }
    int kind() const { return extra() ? 2 : (id - 1) % 4; }
    bool special() const { return kind() == 3; }
    bool campaign() const { return exercise == 5 && id == 1; }
    struct ProbePoint { unsigned tick,x,y; };
    std::vector<ProbePoint> probe;
    unsigned readyFrame=0;
    std::vector<unsigned> readyStops;
    void captureReady(SonicScene current) {
        if(readyStops.empty() || current!=SonicScene::StageReady) return;
        ++readyFrame;
        if(std::find(readyStops.begin(),readyStops.end(),readyFrame)==readyStops.end()) return;
        if(auto* flag=fopen("colors.ready","w")) {
            fprintf(flag,"%u",10000+readyFrame);
            fclose(flag);
            for(int i=0;i<500 && !access("colors.ready",F_OK);++i) usleep(20000);
        }
    }
    bool partnerProbe=false;
    bool load() {
        // Optional controller-only menu selection. onStage replaces this pad
        // with the actual chapter movie only after the guest selects a stage.
        if (campaign()) {
            BossStoryProbe::arm();
            debugGoals = !unlink("night-goals.once");
            if (auto file = fopen("next.once", "r")) {
                int first = 0;
                const bool valid = fscanf(file, "%d", &first) == 1 && (first == 11 || first == 51);
                fclose(file);
                if (!valid || unlink("next.once") || debugGoals) return false;
                debugFirst = first;
            }
            return access("startup.inputs", F_OK) != 0 || readPad("startup.inputs");
        }
        if (!id)
            return true;
        if (id < 1 || id > 64 || exercise < 0 || exercise > 4)
            return false;
        if ((zone() == 7 && kind() != 2) || (blaze() && special()) ||
            (exercise >= 3 && !special()) || (exercise && extra()) ||
            (blaze() && exercise && !(exercise == 2 && kind() < 2)) ||
            (exercise == 2 && special()))
            return false;
        if (exercise != 2) {
            if (exercise != 1 || kind() >= 2 || unlink("pause-probe.once") != 0)
                return true;
        }
        // A progressed QA save enters the map before stage creation.
        // Keep the isolated boss redirect and its ordinary replay inputs.
        partnerProbe=exercise==2 && zone()==1 && kind()==2 && !unlink("partner.once");
        if(auto* file=fopen("ready.once","r")) {
            unlink("ready.once");
            unsigned tick;
            while(fscanf(file,"%u",&tick)==1) readyStops.push_back(tick);
            fclose(file);
        }
        // Optional isolated presentation fixture. Positions are in stage
        // pixels. Never consume a probe during normal play or a campaign.
        if(kind()<2) if(auto file=fopen("probe.once","r")) {
            unlink("probe.once");
            sweep = !access("sweep.once",F_OK);
            switchProbe = sweep && exercise==2 && zone()==3 && !unlink("switch.once");
            ProbePoint point;
            while(fscanf(file,"%u%u%u",&point.tick,&point.x,&point.y)==3) {
                if(point.x>65535 || point.y>65535 || point.tick>36000 ||
                   (!probe.empty() && point.tick<=probe.back().tick)) {
                    fclose(file);
                    return false;
                }
                probe.push_back(point);
            }
            fclose(file);
        }
        return readPad("scenario.once", true);
    }
    bool readPad(const char *path, bool consume = false) {
        pad.clear();
        auto f = fopen(path, "rb");
        if (!f)
            return false;
        if (consume)
            unlink(path);
        int lo;
        while ((lo = fgetc(f)) != EOF) {
            int hi = fgetc(f);
            if (hi < 0 || hi > 15 || pad.size() >= 36000) {
                fclose(f);
                return false;
            }
            pad.push_back(lo + 256 * hi);
        }
        fclose(f);
        return !pad.empty();
    }
    // Follow the nearest approaching collectible in the pipe using only touch.
    int pipeX = 128, pipeY = 160;
    int steer() {
        auto read = [](unsigned addr) -> unsigned {
            return addr >= 0x02000000 && addr < 0x02400000 ? sonic_arm9_word(addr) : 0;
        };
        unsigned work = read(0x0231f5c0), player = read(work + 0x18);
        unsigned list = read(read(work + 0x1c));
        int best = 2000000, x = 0, y = 0, z = 0;
        int risk[9] = {};
        // Clearance along the pipe arc. Equal X increments bunch up at the rim.
        int clearance[19];
        std::fill_n(clearance, 19, 60 * 60);
        constexpr int arcX[] = {-120, -118, -113, -104, -92, -77, -60, -41, -21, 0,
                                21,   41,   60,   77,   92,  104, 113, 118, 120};
        constexpr int arcY[] = {0,   21,  41,  60, 77, 92, 104, 113, 118, 120,
                                118, 113, 104, 92, 77, 60, 41,  21,  0};
        int mines = 0;
        int tapZ = -0x82001, tapX = 0, tapY = 0;
        static const int lane[9] = {-122880, -113527, -86889, -47025, 0,
                                    47025,   86889,   113527, 122880};
        for (unsigned p = read(list + 0xec), i = 0; p && p != list + 0xf4 && i < 256;
             p = read(p + 0xdc), ++i) {
            if (p < 0x02000000 || p > 0x023fff20 || (p & 3))
                break;
            if (read(p + 0x60) & 9)
                continue;
            int px = read(p + 0x20), py = read(p + 0x24), pz = read(p + 0x28);
            if (pz > 0 || pz < -1800000 || px < -150000 || px > 150000)
                continue;
            // SpecialStageObj_IsInReach. Release between taps on destructible targets.
            if (zone() && read(p + 0xc4) && !(read(p + 0x60) & 0x100) && pz > tapZ &&
                pz <= -0xa000 && py >= -0x19000 && py < 150000 && abs(px) <= 0x1e000) {
                tapX = px;
                tapY = py;
                tapZ = pz;
            }
            if (zone() >= 4 && (read(p + 0x68) & 65535) == 13 && pz >= -190000 && py >= -150000 &&
                py <= 60000) {
                ++mines;
                for (int a = 0; a < 19; a++) {
                    int dx = px / 1024 - arcX[a], dy = py / 1024 + arcY[a];
                    clearance[a] = std::min(clearance[a], dx * dx + dy * dy);
                }
            }
            if (zone() && read(p + 0xb4) && pz >= -135000 && py < 70000) {
                for (int i = 0; i < 9; i++)
                    if (abs(lane[i] - px) < 51000)
                        risk[i] += 1;
            }
            if ((read(p + 0x68) & 65535) > 1 || (zone() && (pz > -10000 || py > 110000)))
                continue;
            int score = -pz + abs(px - int(read(player + 0x20))) / 3;
            if (score < best) {
                best = score;
                x = px;
                y = py;
                z = pz;
            }
        }
        int cx = int(read(0x0231eeb4)) >> 12, cy = int(read(0x0231eeb8)) >> 12;
        if (best < 2000000) {
            pipeX = std::clamp(cx + x / 1350, 1, 254);
            pipeY = std::clamp(cy - y / 1350, 1, 190);
        }
        int aim = best < 2000000 ? x : int(read(player + 0x20)), near = 0;
        for (int i = 1; i < 9; i++)
            if (abs(aim - lane[i]) < abs(aim - lane[near]))
                near = i;
        if (risk[near]) {
            int safe = near;
            for (int i = 0; i < 9; i++)
                if (risk[i] * 500000 + abs(aim - lane[i]) <
                    risk[safe] * 500000 + abs(aim - lane[safe]))
                    safe = i;
            static const int height[9] = {3, 35, 65, 84, 91, 84, 65, 35, 3};
            pipeX = std::clamp(cx + lane[safe] / 1350, 1, 254);
            pipeY = std::clamp(cy + height[safe], 1, 190);
        }
        if (tapZ >= -0x82000) {
            if (age % 2)
                return 0;
            int scale = 1350 - tapZ / 300;
            pipeX = std::clamp(cx + tapX / scale, 1, 254);
            pipeY = std::clamp(cy - tapY / scale + ((age / 2) % 3 - 1) * 16, 1, 190);
        }
        if (mines) {
            int chosen = 0, bestGap = -1000000;
            for (int a = 0; a < 19; a++) {
                int gap = clearance[a] - abs(arcX[a] - aim / 1024) * 3;
                if (gap > bestGap) {
                    bestGap = gap;
                    chosen = a;
                }
            }
            pipeX = cx + arcX[chosen] * 3 / 4;
            pipeY = cy + std::max(3, arcY[chosen] * 3 / 4);
        }
        // Launch from the rim to pass above full-width mine rows.
        if (zone() == 5 && ((age >= 2648 && age < 2720) || (age >= 3020 && age < 3105))) {
            pipeX = age < 2800 ? 224 : 32;
            pipeY = 8;
        }
        if (zone() == 5 && age >= 2855 && age < 2920) {
            pipeX = 32;
            pipeY = 8;
        }
        if (zone() == 5 && age >= 2250 && age < 2376) {
            pipeX = age < 2345 ? 158 : 128;
            pipeY = 129;
        }
        if (zone() == 5) {
            for (int wall : {4490, 5645, 6425, 6695}) {
                if (age >= wall - 42 && age < wall + 20) {
                    pipeX = wall == 6425 ? 224 : 32;
                    pipeY = 8;
                }
            }
        }
        // Move clear of the two rotating mine walls before their leading edge.
        if (zone() == 3 && ((age >= 2550 && age < 2610) || (age >= 2888 && age < 2948))) {
            pipeX = age < 2700 ? 32 : 224;
            pipeY = 64;
        }
        if (age % 30 == 0)
            fprintf(stderr, "steer %d %d %d %d %d %d %d %d %d\n", age, x, y, z, cx, cy, pipeX,
                    pipeY, read(player + 0x148));
        return (1 << 28) | (pipeX << 12) | (pipeY << 20);
    }
    int chapter = -1;
    bool results = false;
    int currentStage() const {
        return (bus_debug_read8(9, guest::usaRev0.stageSelection.address) + 1) * 10 + 1 + bus_debug_read8(9, 0x022c457d);
    }
    void onStage() {
        entered = true;
        int current = currentStage();
        char path[48];
        snprintf(path, sizeof(path), "chapter%d.inputs", current);
        if (!readPad(path))
            pad.clear();
        origin = -1;
        results = false;
        chapter = current;
        fprintf(stderr, "chapter %d inputs=%zu progress=%u\n", chapter, pad.size(),
                sonic_arm9_word(0x022c468c) & 65535);
    }
    int input(unsigned frame) {
        if (!entered) {
            if (campaign() && frame < pad.size())
                return pad[frame];
            if ((campaign() || partnerProbe) && frame > 1400) {
                // A selects the unlocked zone. The confirmation defaults to No.
                if (frame >= 1800 && frame % 90 >= 24 && frame % 90 < 28)
                    return (1 << 28) | (96 << 12) | (126 << 20);
                return frame % 45 < 4 ? 1 : 0;
            }
            const auto press = [frame](unsigned start) { return frame - start < 4; };
            return press(330) || press(920) ? 8 : press(1040) || press(1160) ? 1 : 0;
        }
        int timer = sonic_arm9_word(guest::usaRev0.stageTimer.address);
        if (campaign()) {
            if (previous == int(SonicScene::Results))
                results = true;
            // Back-to-back acts bypass the story entry hook.
            if (results && timer == 0 && currentStage() != chapter)
                onStage();
            if (results || previous == int(SonicScene::BossVictory))
                return frame % 30 < 4 ? 1 : 0;
            // Only assist the requested QA chapters. Keep the collision,
            // final attack, results and save writes in the guest.
            const int first = debugGoals ? 41 : debugFirst;
            if (first && chapter >= first && chapter <= first + 1 &&
                previous == int(SonicScene::Gameplay)) {
                const bool second = chapter != first;
                const int x = first == 41 ? (second ? 41664 : 31080) :
                              first == 51 ? (second ? 28604 : 29184) : (second ? 24320 : 20736);
                const int y = first == 41 ? (second ? 912 : 2192) :
                              first == 51 ? (second ? 2000 : 912) : (second ? 4368 : 1616);
                const int start = debugGoals ? 100 : 90;
                const unsigned player = sonic_arm9_word(guest::usaRev0.playerWork.address);
                if (timer >= start && timer < (debugGoals ? 110 : 280) &&
                    player >= 0x02000000 && player < 0x023ff000) {
                    bus_device_write32(9, player + 16, (x - (debugGoals ? 96 : 320)) << 8);
                    bus_device_write32(9, player + 20, (y + (debugGoals ? -16 : 34)) << 8);
                    if (timer == start) fprintf(stderr, "debug-goal %d %d\n", chapter, timer);
                }
            }
            // Huge Crisis selects different attacks at low health. Preserve
            // the opening attack and reduce HP just before the first hit.
            if (debugFirst && chapter == debugFirst + 2 && timer == (debugFirst == 51 ? 309 : 1) &&
                (sonic_arm9_word(0x02369ac8) & 65535) == 8) {
                bus_device_write16(9, 0x02369ac8, 1);
                fprintf(stderr, "debug-boss %d %d\n", chapter, timer);
            }
            if (pad.empty())
                return 0;
        }
        if(!probe.empty() && timer>0 && previous==int(SonicScene::Gameplay)) {
            // Isolated Night Carnival presentation test. Drive switch slot
            // zero through both states, never change normal runs or saves.
            if(switchProbe && timer>=268 && timer<=324)
                bus_device_write16(9,0x0236a2bc,timer<324?60:0);
            const auto player=sonic_arm9_word(guest::usaRev0.playerWork.address);
            if(player>=0x02000000 && player<0x023ff000) {
                for(auto it=probe.rbegin();it!=probe.rend();++it) {
                    if(it->tick>unsigned(timer)) continue;
                    // A pair outside the stage extent ends positioning. The
                    // remaining movie uses only pad input and guest physics.
                    if(it->x==65535 && it->y==65535) break;
                    // Dead Line Act 1 disables the fall check in Player_In.
                    // In the isolated death probe, supply the side contacts
                    // consumed by Player_CheckCrushed for a single tick.
                    if(id==25 && exercise==2 && it->x==65535 && it->y==0) {
                        if(it->tick==unsigned(timer)) {
                            bus_device_write32(9,player+0x32c,sonic_arm9_word(player+0x32c)|0x800);
                            bus_device_write32(9,player+0x58,sonic_arm9_word(player+0x58)|12);
                        }
                        break;
                    }
                    // Isolated sprite surveys pass through hazards. Hold the
                    // USA Player_OnHurt guard so one hit cannot lose the stage.
                    if(sweep) bus_device_write16(9,player+0x3c4,2);
                    bus_device_write32(9,player+16,it->x<<8);
                    bus_device_write32(9,player+20,it->y<<8);
                    break;
                }
            }
        }
        // Optional pause/zoom regression. Use presentation age here because
        // the guest clock stops while the pause menu is open.
        if(exercise==1 && !probe.empty() && age>=130 && age<600)
            return age<134 ? 8 : (age>=570 && age<574 ? 1 : 0);
        if (!pad.empty()) {
            // The timer stops on defeat. Continue the epilogue on vblanks.
            if (kind() == 2 && previous == int(SonicScene::BossVictory) && age > 180 &&
                sonic_arm9_word(0x02369ac8) == 0x80000)
                return frame % 45 < 4 ? 1 : 0;
            if (zone() == 6 && kind() == 2 && origin >= 0 && timer >= origin + int(pad.size()) &&
                sonic_arm9_word(0x02369ac8) == 0x80001)
                return 1 + (frame & 1);
            if (origin < 0 && timer == 3)
                origin = timer;
            unsigned t = origin < 0 ? unsigned(-1) : unsigned(timer - origin);
            return t < pad.size() ? pad[t] : 0;
        }
        if (extra())
            return frame % 90 < 15 ? 1 : 16;
        if (exercise == 3 && age && frame % 40 < 4)
            return 1;
        if (!age) {
            if (special() && previous == int(SonicScene::SpecialStageIntro) && frame % 45 < 6)
                return (1 << 28) | (128 << 12) | (96 << 20);
            return 0;
        }
        if (exercise == 4)
            return steer();
        if (exercise == 1 && age >= 60 && age < 180)
            return age < 64 ? 8 : (age >= 155 && age < 159 ? 1 : 0);
        if (special())
            return (1 << 28) | ((age % 120 < 60 ? 60 : 196) << 12) | (110 << 20);
        return 16 | ((age % 90 >= 35 && age % 90 < 48) ? 1 : 0);
    }
    void sample(unsigned frame, SonicScene scene, int lcd, int width, const uint32_t *pixels, bool gauge) {
        if (((debugGoals && chapter == 43) || (debugFirst && chapter == debugFirst + 2)) && scene == SonicScene::BossBattle && frame % 60 == 0)
            fprintf(stderr, "boss-gauge %u %d\n", sonic_arm9_word(guest::usaRev0.stageTimer.address), gauge);
        if (campaign() && frame % 60 == 0) {
            fprintf(stderr, "story %u %d %u %u %u %u %u\n", frame, chapter,
                    sonic_arm9_word(0x022c468c) & 65535, sonic_arm9_word(0x022c456e) & 65535,
                    sonic_arm9_word(guest::usaRev0.stageTimer.address), unsigned(scene), sonic_arm9_word(0x02369ac8));
            const auto who = sonic_arm9_word(0x022c4560);
            fprintf(stderr, "character %u %u\n", frame, who);
            fprintf(stderr, "blaze %u %u\n", frame, sonic_arm9_word(0x022c46e4) & 65535);
            const auto actor = sonic_arm9_word(guest::usaRev0.playerWork.address);
            if (entered && actor >= 0x02000000 && actor <= 0x023ffc50 && !(actor & 3))
                fprintf(stderr, "actor %u %u %u\n", frame, who, bus_debug_read8(9, actor + 0x324));
            if (entered)
                nds_io_flush_cartridge_save();
        }
        if (!entered)
            return;
        if (extra()) {
            unsigned work = sonic_arm9_word(0x0231f52c);
            if (work >= 0x02000000 && work < 0x023ff000) {
                unsigned task = sonic_arm9_word(work + 8);
                if (task >= 0x02000000 && task < 0x023ffff0 &&
                    sonic_arm9_word(task + 8) == 0x022ff008) {
                    ++age;
                    if (age % 15 == 0)
                        fprintf(stderr, "extra %u %u %u %u %u\n", frame,
                                sonic_arm9_word(work + 0x44), sonic_arm9_word(work + 0x4c),
                                sonic_arm9_word(work + 0x18) & 65535, sonic_arm9_word(work + 4));
                }
            }
        }
        // Some overlays allocate the player one frame before the countdown.
        if (!extra() && (age || scene == SonicScene::SpecialStagePlay ||
                         ((scene == SonicScene::Gameplay || scene == SonicScene::BossBattle) &&
                          sonic_arm9_word(guest::usaRev0.stageTimer.address) != 0)))
            ++age;
        if (!extra() && (kind() == 2 || (campaign() && chapter % 10 == 3)) && frame % 15 == 0) {
            // Campaign age spans multiple stages. Compare hits by the boss clock.
            const int tick = campaign() ? int(sonic_arm9_word(guest::usaRev0.stageTimer.address)) : age;
            fprintf(stderr, "health %d %x %x %x\n", tick, sonic_arm9_word(0x02369ac8),
                    sonic_arm9_word(0x02369ac4), sonic_arm9_word(0x0208fe70));
        }
        // Motion audits sample the guest before any host projection. Include
        // repeated clocks (hit stop, result pan) in presentation order.
        if (exercise==2 && scene==SonicScene::Gameplay && margins::tracePlayer()) {
            const auto actor=sonic_arm9_word(guest::usaRev0.playerWork.address);
            if(actor>=0x02000000 && actor<=0x023ffc10)
                fprintf(stderr,"contact %u %u %u %u %u %u\n",frame,sonic_arm9_word(guest::usaRev0.stageTimer.address),
                    sonic_arm9_word(actor+0x3e8),sonic_arm9_word(actor+0x32c),
                    bus_debug_read8(9,0x022c45a5),sonic_arm9_word(actor+0x3ae)&65535);
        }
        if (int(scene) == previous && frame % 15)
            return;
        previous = int(scene);
        // SpecialStage_Init stores the index at +4 and player pointer at +0x18.
        // The special player uses pipe coordinates, distinct from stage x/y.
        uint32_t work = sonic_arm9_word(0x0231f5c0);
        bool validWork = special() && work >= 0x02000000 && work <= 0x023fffc0;
        uint32_t player = special() ? (validWork ? sonic_arm9_word(work + 0x18) : 0)
                                    : sonic_arm9_word(guest::usaRev0.playerWork.address);
        bool live = player >= 0x02000000 && player <= 0x023ffc50 && !(player & 3);
        uint32_t hash = 2166136261u;
        for (int i = 0; i < 256 * 192; i += 97)
            hash = (hash ^ pixels[i]) * 16777619u;
        int index = validWork ? int(sonic_arm9_word(work + 4)) : -1;
        if (blaze() && live && age)
            fprintf(stderr, "actor %u %u %u\n", frame, sonic_arm9_word(0x022c4560),
                    bus_debug_read8(9, player + 0x324));
        if (exercise >= 3 && special()) {
            // A boundary fixture for the quota and award code. Leave the
            // outcome, the clear sequence and the emerald bit to the game.
            unsigned hud = sonic_arm9_word(0x0231f5bc);
            bool playing =
                scene == SonicScene::SpecialStagePlay && live && validWork && index == zone();
            if (exercise == 3 && playing && !quotaSet && age > 400 &&
                sonic_arm9_word(player + 0x148) < 500) {
                bus_device_write16(9, player + 0x148, 500);
                quotaSet = true;
            }
            fprintf(stderr, "reward %u %d %u %u %u %u %u\n", frame, index,
                    playing ? sonic_arm9_word(player + 0x148) : 0,
                    hud >= 0x02000000 && hud < 0x023ff000 ? sonic_arm9_word(hud + 0xae4) : 0,
                    validWork ? sonic_arm9_word(work + 0x24) : 0,
                    sonic_arm9_word(0x022c4588) & 65535, validWork ? sonic_arm9_word(work + 8) : 0);
        }
        const bool paused = exercise == 1 && stage_pause_active();
        fprintf(stderr,
                "qa frame=%u scene=%d age=%d zone=%u act=%u time=%u live=%d x=%d y=%d rings=%u "
                "pause=%u index=%d lcd=%d width=%d image=%u\n",
                frame, previous, age, bus_debug_read8(9, guest::usaRev0.stageSelection.address),
                bus_debug_read8(9, 0x022c457d), sonic_arm9_word(guest::usaRev0.stageTimer.address), live,
                live ? int(sonic_arm9_word(player + (special() ? 0x20 : 16))) : 0,
                live ? int(sonic_arm9_word(player + (special() ? 0x24 : 20))) : 0,
                live && !special() ? sonic_arm9_word(player + 0x3ae) & 65535 : 0, unsigned(paused),
                index, lcd, width, hash);
    }
};
static Scenario scenario;
extern "C" void android_story_entry(uint32_t *regs) {
    if (!scenario.id || (scenario.entered && !scenario.campaign()) || regs[12] != 0x0203051c ||
        regs[0] != 0 || regs[1] != 0x0204d834)
        return;
    // Isolate test movies from RTC seeding before stage object creation.
    if (scenario.exercise == 2 || scenario.campaign()) {
        bus_device_write16(9, 0x0208fe70, 12345);
        bus_device_write16(9, 0x0208fe72, 0);
    }
    if (scenario.campaign()) {
        if (!scenario.entered && scenario.debugFirst) {
            const int zone = scenario.debugFirst / 10 - 1;
            fprintf(stderr, "debug-entry %d %d\n", scenario.currentStage(), scenario.debugFirst);
            bus_device_write16(9, guest::usaRev0.stageSelection.address, zone);
        }
        scenario.onStage();
        return;
    }
    scenario.entered = true;
    bus_device_write16(9, guest::usaRev0.stageSelection.address,
                       scenario.zone() | ((scenario.special() ? 0 : scenario.kind()) << 8));
    if (scenario.blaze())
        bus_device_write16(9, 0x022c4560, 1);
    if (scenario.kind()==2 && !scenario.exercise && !unlink("ascent.once")) {
        scenario.ascent=true;
        regs[0]=1;
        regs[1]=0x022e05f0; // TransformDemo_Create in overlay 1
    }
    if (scenario.extra()) {
        regs[0] = 1;
        regs[1] = 0x02300378;
    }
    if (scenario.special()) {
        // SceneChange_ToSpecialStage uses overlay 1 and SpecialStage_Start.
        regs[0] = 1;
        regs[1] = 0x0230c9f4;
    }
    fprintf(stderr, "qa entry=%d exercise=%d inputs=%zu\n", scenario.id, scenario.exercise,
            scenario.pad.size());
}

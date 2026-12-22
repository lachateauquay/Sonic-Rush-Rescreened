// Each command is two R32UI texels. Opaque ARGB is already resolved.
// Otherwise bits 24..30 encode master brightness, bits 6,7,14 the effect.
static inline void android_effect(uint32_t* out, uint32_t* aux, const Unit& u,
                                  const Pixel& a, const Pixel& b, bool enabled) {
    unsigned effect=0, x=0, y=0;
    const bool target=u.bldcnt & (unsigned(b.target)<<8);
    if (a.alpha5 && target) {
        effect=4; x=a.alpha5;
    } else if (!a.alpha5 && a.alpha && target) {
        effect=1;
        x=a.alpha==255 ? u.eva : a.alpha;
        y=a.alpha==255 ? u.evb : 16-x;
    } else if (enabled && (u.bldcnt & a.target)) {
        effect=(u.bldcnt>>6)&3;
        if (effect==1 && (!target || a.alpha5)) effect=0;
        x=effect==1 ? u.eva : u.evy;
        y=u.evb;
    }
    unsigned master=((u.master_bright>>14)<<5) | std::min(16u,unsigned(u.master_bright&31));
    *out=(a.color&0x3f3f3fu)|(master<<24)|((effect&3)<<6)|((effect&4)<<12);
    *aux=(b.color&0x3f3f3fu)|(x<<24)|((y&24)<<19)|((y&7)<<29);
}

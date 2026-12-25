#pragma once

// Local QA. Only approach, boost supply and (in award mode) quota are assisted.
// Neither the portal transition nor the emerald award is written by this probe.
struct PortalProbe {
    unsigned first=0;
    bool supplied=false;
    // A host input sample can fall inside the player update. Keep the
    // fixture in position only through the last approach tick, then release.
    void approach(unsigned p) {
        bus_device_write16(9,p+0x350,4096);
        bus_device_write32(9,p+16,16192*256);
        bus_device_write32(9,p+20,1710*256);
    }
    unsigned input(unsigned frame,unsigned t,unsigned p,int mode,FILE*) {
        if(sonic_arm9_word(0x022c4578)&64) {
            if(!first) first=frame;
            if(mode==1 && !supplied && frame>first+850) {
                unsigned w=sonic_arm9_word(0x0231f5c0);
                if(w>=0x02000000 && w<0x023fffc0 && !sonic_arm9_word(w+4)) {
                    unsigned a=sonic_arm9_word(w+24);
                    if(a>=0x02000000 && a<0x023ff000 && sonic_arm9_word(a+0x148)<500) {
                        bus_device_write16(9,a+0x148,500);
                        supplied=true;
                    }
                }
            }
            return (frame%45<6?(1<<28)|(128<<12)|(96<<20):0)|(frame%30<4);
        }
        if(p<0x02000000 || p>0x023ff000 || !t) return 0;
        if(t==534 || t==1100)
            fprintf(stderr,"portal-result %u %u %d\n",t,sonic_arm9_word(0x022c4588)&65535,int(supplied));
        const bool second=first && t>=610;
        unsigned contact=second?695:235;
        if(t+85>=contact && t<=contact) {
            if(t==contact) bus_device_write16(9,p+0x350,4096);
            int x=(second?16192:12608)-(t<contact?160:0);
            bus_device_write32(9,p+16,x*256);
            bus_device_write32(9,p+20,(second?1710:2350)*256);
        }
        return t>=contact+10 && t<950 && (!first || second)?2048:0;
    }
};

#pragma once
#include <algorithm>
#include <cstdint>

// Output-rate stereo PCM. If a late game frame would consume the reserve,
// overlap two similar sections of the current burst. No allocation, locks,
// or separate phase decisions per channel.
namespace rush_audio {
// Only large mixer bursts already supply at least one 60 Hz frame of headroom.
constexpr unsigned reserve_ms(unsigned burst, unsigned rate) {
    return burst*60>=rate ? 10 : 14;
}
// Loading can block the mixer for several frames. Build a temporary
// cushion using the existing overlap path, without raising the steady
// target or changing the hardware buffer. StageReady drains the surplus.
constexpr unsigned callback_reserve(unsigned normal, bool loading) {
    // A 20 ms emulator callback can consume another burst before the
    // producer wakes. Small-burst devices do not need that extra latency.
    return loading ? (normal==10 ? 62u : 38u) : normal;
}
// A missed producer deadline often precedes a second one. Rebuild a
// single extra guest tick while the queue recovers, then decay to normal.
constexpr unsigned recovery_reserve(unsigned normal,bool loading,unsigned remaining,unsigned rate) {
    if(loading) return callback_reserve(normal,true);
    if(!remaining || !rate) return normal;
    return normal+std::min(16u,unsigned(uint64_t(remaining)*32/rate));
}
// Drain a backlog after a device callback stalls. Leave ordinary clock
// drift and title-card regulation alone within 40 ms of the target.
constexpr int catch_up(int adjustment,int delta,unsigned rate) {
    return delta>int(rate/25) ? std::max(adjustment,std::min(delta/2,int(rate/33))) : adjustment;
}
constexpr unsigned target_frames(unsigned burst, unsigned rate, unsigned source) {
    return std::clamp(burst*source/rate+source*(reserve_ms(burst,rate)+8)/1000,875u,2050u);
}

// Last resort for a short producer stall. Keep the last stereo waveform,
// repeat a phase-matched period and blend back into fresh PCM. Never wait
// for the producer. Bound recovery even if the game hangs.
class Continuity {
    static constexpr int capacity=1024;
    int16_t history[capacity][2]{};
    int next=0, valid=0, lag=0, offset=0, gap=0, fade=0, limit=0;
    int sample(int back,int ch) const {
        return history[(next+capacity-back)%capacity][ch];
    }
    void match() {
        const int high=std::min(valid-fade,capacity-fade);
        int64_t best=INT64_MAX;
        // Bound the search to one history buffer, sampling both channels.
        for(int d=2*fade;d<=high;++d) {
            int64_t cost=0;
            for(int i=1;i<=fade;i+=std::max(1,fade/16)) {
                for(int c=0;c<2;++c) {
                    int diff=sample(i,c)-sample(d+i,c);
                    cost+=int64_t(diff)*diff;
                }
            }
            if(cost<best) { best=cost; lag=d; }
        }
    }
    int loop(int c) const {
        int back=lag-offset;
        int v=sample(back,c);
        if(back<fade) v+=(sample(back+lag,c)-v)*(fade-back)/fade;
        return v;
    }
public:
    void reset(int rate,int maximumMs=60) {
        next=valid=lag=offset=gap=0;
        fade=std::clamp(rate/500,32,128);
        limit=rate*std::clamp(maximumMs,1,160)/1000;
    }
    // Return how many absent frames could actually be reconstructed.
    int fill(int16_t* pcm,int n,int ready) {
        if(ready && gap) {
            const int blend=std::min(ready,fade);
            for(int i=0;i<blend;++i) {
                for(int c=0;c<2;++c) {
                    int prev=lag && gap<limit ? loop(c)*std::min(fade,limit-gap)/fade : 0;
                    auto& v=pcm[2*i+c];
                    v=prev+(v-prev)*(i+1)/blend;
                }
                if(lag && ++offset==lag) offset=0;
            }
            gap=lag=offset=valid=0;
        }
        for(int i=std::max(0,ready-capacity);i<ready;++i) {
            history[next][0]=pcm[2*i];
            history[next][1]=pcm[2*i+1];
            next=(next+1)%capacity;
        }
        valid=std::min(capacity,valid+ready);
        if(ready==n) return 0;
        if(!gap) match();
        int filled=lag ? std::min(n-ready,limit-gap) : 0;
        for(int i=0;i<filled;++i) {
            for(int c=0;c<2;++c)
                pcm[2*(ready+i)+c]=loop(c)*std::min(fade,limit-gap-i)/fade;
            if(++offset==lag) offset=0;
        }
        gap=std::min(limit,gap+n-ready);
        std::fill(pcm+2*(ready+filled),pcm+2*n,0);
        return filled;
    }
};

// Only touch the current burst when stretching available PCM.
inline int extend(int16_t* pcm, int count, int ready, int reserve, int requested) {
    if (requested<=0 || ready<count/2 || count<96 || count>2048) return -1;
    const int fade=count/8;
    const int start=std::min(ready-fade, count*3/8);
    const int low=std::max({count-ready, count/6, std::min(requested/2,count/4)});
    const int high=std::min({start, count*3/8, reserve});
    if (low>high) return -1;

    int lag=low;
    int64_t best=INT64_MAX;
    for(int offset=low;offset<=high;++offset) {
        int64_t cost=0;
        // Bound the search to about 32 stereo pairs per candidate.
        for(int i=start;i<start+fade;i+=std::max(1,fade/32)) {
            for(int ch=0;ch<2;++ch) {
                const int diff=pcm[2*i+ch]-pcm[2*(i-offset)+ch];
                cost+=int64_t(diff)*diff;
            }
        }
        if(cost<best) { best=cost; lag=offset; }
    }
    // Move backwards so both inputs survive until the crossfade reads them.
    for(int i=count-1;i>=start;--i) {
        for(int ch=0;ch<2;++ch) {
            const int delayed=pcm[2*(i-lag)+ch];
            if(i>=start+fade) pcm[2*i+ch]=delayed;
            else {
                const int original=pcm[2*i+ch];
                pcm[2*i+ch]=original+(delayed-original)*(i-start)/fade;
            }
        }
    }
    return count-lag;
}
}

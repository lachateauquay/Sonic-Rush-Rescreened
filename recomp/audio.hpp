#pragma once
#include <aaudio/AAudio.h>
#include "stretch.hpp"
#include <atomic>
#include <algorithm>
#include <cstdint>

// Single producer (DS mixer) and single consumer (AAudio callback).
// Only the consumer resamples. No locks or allocation on the audio thread.
class GameAudio {
    // Leave space for an emulator callback suspension. The playback
    // threshold is still target, independent of this overflow limit.
    static constexpr unsigned capacity=16384;
    int16_t pcm[capacity][2]{};
    alignas(64) std::atomic<unsigned> head{0}, tail{0};
    std::atomic<unsigned> missing{0}, extended{0}, corrections{0};
    rush_audio::Continuity continuity;
    std::atomic<unsigned> reconstructed{0};
    unsigned reserveMs=14, recovering=0; // output frames, callback-owned
    std::atomic<bool> loading{false}, readyScreen{false}, coldTitle{false};
    unsigned phase=0, source=0, output=0, target=0, prime=0, dropped=0;
    // Producer-side measurements at every enqueue, independent of log cadence.
    uint64_t queuedTotal=0, chunks=0;
    bool playing=false; // callback-owned until stream close
    AAudioStream* stream=nullptr;
    int burst=0, buffer=0, xruns=0;
    uint64_t lastChange=0;

    // Device starvation is independent of the PCM queue. Adjust the Android
    // buffer on the producer only, and return to two bursts after stability.
    void tuneBuffer() {
        if(buffer<=0 || burst<=0 || chunks%30) return;
        const int count=AAudioStream_getXRunCount(stream);
        if(count<0) return;
        int requested=buffer;
        if(count>xruns) {
            lastChange=chunks;
            if(buffer<4*burst) requested=std::min(4*burst,buffer+burst);
        } else if(buffer>2*burst && chunks-lastChange>=900) {
            requested=std::max(2*burst,buffer-burst);
        }
        xruns=count;
        if(requested==buffer) return;
        lastChange=chunks;
        int applied=AAudioStream_setBufferSizeInFrames(stream,requested);
        if(applied>0) buffer=applied;
    }

    static aaudio_data_callback_result_t callback(AAudioStream*, void* user,
                                                   void* data, int32_t n) {
        auto& a=*static_cast<GameAudio*>(user);
        auto out=static_cast<int16_t*>(data);
        unsigned r=a.tail.load(std::memory_order_relaxed);
        unsigned w=a.head.load(std::memory_order_acquire);
        // The device pre-fills several bursts immediately on start. Service
        // that request during silent ROM initialization, before draining PCM.
        if(!a.playing) {
            if(w-r<a.prime) {
                std::fill_n(out,n*2,0);
                return AAUDIO_CALLBACK_RESULT_CONTINUE;
            }
            a.playing=true;
        }
        // Compensate for drift between the DS clock and the hardware clock.
        // Ignore a burst of variation, then slew at most 0.5 percent.
        const int delta=int(w-r)-int(a.target);
        int adjust=std::clamp(delta/4,-int(a.source/200),int(a.source/200));
        if (std::abs(delta)<int(a.source/120)) adjust=0;
        // Release loading headroom during the non-interactive title card.
        if(a.readyScreen.load(std::memory_order_relaxed) && delta>int(a.source/100))
            adjust=std::min(delta/2,int(a.source/80));
        adjust=rush_audio::catch_up(adjust,delta,a.source);
        const unsigned increment=int(a.source)+adjust;
        const auto initialPhase=a.phase;
        const auto initialRead=r;
        int ready=0;
        for(int i=0;i<n;++i) {
            if(w-r<2) {
                w=a.head.load(std::memory_order_acquire);
                if(w-r<2) break;
            }
            for(int ch=0;ch<2;++ch) {
                int x=a.pcm[r%capacity][ch], y=a.pcm[(r+1)%capacity][ch];
                *out++=x+int64_t(y-x)*a.phase/a.output;
            }
            a.phase+=increment;
            r+=a.phase/a.output;
            a.phase%=a.output;
            ++ready;
        }
        // Keep the platform reserve of source available after this callback.
        const auto extra=a.coldTitle.load(std::memory_order_relaxed)?a.output:a.recovering;
        const auto ms=rush_audio::recovery_reserve(a.reserveMs,a.loading.load(std::memory_order_relaxed),extra,a.output);
        const int reserve=int(a.output*ms/1000);
        const int remaining=int(uint64_t(w-r)*a.output/increment);
        int consumed=rush_audio::extend(static_cast<int16_t*>(data),n,ready,reserve,
                                        reserve-remaining);
        if(consumed>=0) {
            const uint64_t elapsed=initialPhase+uint64_t(consumed)*increment;
            r=initialRead+elapsed/a.output;
            a.phase=elapsed%a.output;
            a.extended.fetch_add(n-consumed,std::memory_order_relaxed);
            a.corrections.fetch_add(1,std::memory_order_relaxed);
            ready=n;
        }
        const int repaired=a.continuity.fill(static_cast<int16_t*>(data),n,ready);
        // React to a near miss before a second late mixer batch can
        // exhaust the ring. Use the original fill, before overlap repair.
        if(ready<n || remaining<int(a.output/250)) a.recovering=a.output;
        else a.recovering-=std::min(a.recovering,unsigned(n));
        if(repaired) a.reconstructed.fetch_add(repaired,std::memory_order_relaxed);
        if(ready+repaired<n) a.missing.fetch_add(n-ready-repaired,std::memory_order_relaxed);
        a.tail.store(r,std::memory_order_release);
        return AAUDIO_CALLBACK_RESULT_CONTINUE;
    }
public:
    bool open(unsigned rate, bool resuming) {
        source=rate;
        AAudioStreamBuilder* b=nullptr;
        if(AAudio_createStreamBuilder(&b)!=AAUDIO_OK) return false;
        AAudioStreamBuilder_setPerformanceMode(b,AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(b,AAUDIO_USAGE_GAME);
        AAudioStreamBuilder_setChannelCount(b,2);
        AAudioStreamBuilder_setFormat(b,AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setDataCallback(b,callback,this);
        AAudioStreamBuilder_setSharingMode(b,AAUDIO_SHARING_MODE_EXCLUSIVE);
        if(AAudioStreamBuilder_openStream(b,&stream)!=AAUDIO_OK) {
            AAudioStreamBuilder_setSharingMode(b,AAUDIO_SHARING_MODE_SHARED);
            if(AAudioStreamBuilder_openStream(b,&stream)!=AAUDIO_OK) stream=nullptr;
        }
        AAudioStreamBuilder_delete(b);
        if(!stream) return false;
        output=AAudioStream_getSampleRate(stream);
        if(output<source) { close(); return false; }
        burst=AAudioStream_getFramesPerBurst(stream);
        buffer=AAudioStream_setBufferSizeInFrames(stream,2*burst);
        lastChange=0;
        xruns=0;
        reserveMs=rush_audio::reserve_ms(burst,output);
        target=rush_audio::target_frames(burst,output,source);
        // On resume PCM arrives immediately, while the device is filling
        // its buffer and Android is restoring the surface. Cover that first
        // drain once. Keep normal play on the same low-latency target.
        const unsigned warmup=std::min(unsigned(std::max(buffer,0))*source/output,source/25);
        // The first audible callback can also coincide with cold asset loads.
        // Cover one additional burst on launch and the full buffer on resume.
        prime=target+(resuming ? warmup : std::min(warmup,source/60));
        recovering=0;
        queuedTotal=chunks=0;
        continuity.reset(output,160);
        reconstructed=0; missing=0; extended=0; corrections=0;
        dropped=0;
        fprintf(stderr,"AAudio rate=%u burst=%d buffer=%d mode=%d queue=%u\n",
            output,burst,buffer,AAudioStream_getPerformanceMode(stream),target);
        if(AAudioStream_requestStart(stream)!=AAUDIO_OK) { close(); return false; }
        return true;
    }
    void setLoading(bool active,bool ready,bool title) {
        // First visit may compile shaders during the title-to-menu transition.
        // Never retain startup headroom while the user browses menus.
        coldTitle.store(title && chunks<600,std::memory_order_relaxed);
        loading.store(active,std::memory_order_relaxed);
        readyScreen.store(ready,std::memory_order_relaxed);
    }
    bool push(const short* data,unsigned frames) {
        if(!stream || AAudioStream_getState(stream)==AAUDIO_STREAM_STATE_DISCONNECTED) return false;
        unsigned w=head.load(std::memory_order_relaxed);
        // Wait through silent cartridge initialization before enqueuing PCM.
        if(w==0 && tail.load()==0 && std::all_of(data,data+frames*2,[](short v){return v==0;}))
            return true;
        unsigned used=w-tail.load(std::memory_order_acquire);
        if(used+frames>capacity) { dropped+=frames; return true; }
        for(unsigned i=0;i<frames;++i) {
            pcm[w%capacity][0]=*data++;
            pcm[w%capacity][1]=*data++;
            ++w;
        }
        queuedTotal+=used;
        ++chunks;
        head.store(w,std::memory_order_release);
        tuneBuffer();
        return true;
    }
    void report() {
        fprintf(stderr,"audio queued=%u missing=%u dropped=%u xruns=%d stretched=%u corrections=%u queued_total=%llu chunks=%llu source=%u reconstructed=%u device_buffer=%d\n",
            head.load()-tail.load(),missing.load(),dropped,AAudioStream_getXRunCount(stream),extended.load(),corrections.load(),
            (unsigned long long)queuedTotal,(unsigned long long)chunks,source,reconstructed.load(),buffer);
    }
    void close() {
        if(stream) AAudioStream_close(stream);
        stream=nullptr;
        loading=false; readyScreen=false;
        playing=false;
        head=0; tail=0; phase=0;
    }
};

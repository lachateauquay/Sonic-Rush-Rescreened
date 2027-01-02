#pragma once
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace desktop {
using PaceClock=std::chrono::steady_clock;

// Sleep on a high-resolution timer and spin for the last moment only.
class PreciseWait {
    HANDLE timer=CreateWaitableTimerExW(nullptr,nullptr,2,TIMER_ALL_ACCESS);
public:
    PreciseWait()=default;
    PreciseWait(const PreciseWait&)=delete;
    ~PreciseWait() { if(timer) CloseHandle(timer); }
    void until(PaceClock::time_point when) const {
        const auto wake=when-std::chrono::microseconds(350);
        LARGE_INTEGER due{};
        due.QuadPart=std::chrono::duration_cast<std::chrono::nanoseconds>(PaceClock::now()-wake).count()/100;
        if(due.QuadPart<0) {
            if(timer && SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)) WaitForSingleObject(timer,INFINITE);
            else std::this_thread::sleep_until(wake);
        }
        while(PaceClock::now()<when) YieldProcessor();
    }
};

// Recovers the true refresh clock from wake-up times that arrive a bit late.
struct RefreshEstimate {
    double nominal, period=nominal, spread=0;
    PaceClock::time_point edge{};
    int good=0, bad=0;
    explicit RefreshEstimate(double ns):nominal(ns) {}
    bool settled() const { return good>90 && spread<nominal*.2; }
    // False once the wake-ups stop making sense.
    bool add(PaceClock::time_point now) {
        if(edge==PaceClock::time_point{}) { edge=now; return true; }
        const double gap=std::chrono::duration<double,std::nano>(now-edge).count();
        const double count=std::round(gap/period);
        if(count<1) return ++bad<100;   // a sleeping display returns at once
        if(count>8) { edge=now; good=0; return true; }
        const double error=gap-count*period;
        edge+=std::chrono::nanoseconds(int64_t(count*period+.1*error));
        period=std::clamp(period+.005*error/count,nominal*.99,nominal*1.01);
        spread+=(std::abs(error)-spread)*.02;
        bad=0;
        ++good;
        return true;
    }
};

// Follows the vertical blank of the monitor that holds the window.
class Refresh {
    std::mutex lock;
    std::atomic<bool> stop{false};
    std::atomic<HMONITOR> monitor{nullptr};
    PaceClock::time_point last{};
    double period=0;   // ns, 0 until the estimate has settled
    std::thread worker;

    static Microsoft::WRL::ComPtr<IDXGIOutput> find(HMONITOR wanted) {
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if(FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        for(UINT a=0;factory->EnumAdapters1(a,&adapter)==S_OK;++a) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            for(UINT o=0;adapter->EnumOutputs(o,&output)==S_OK;++o) {
                DXGI_OUTPUT_DESC desc{};
                if(SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor==wanted) return output;
            }
        }
        return {};
    }
    void forget() { std::lock_guard<std::mutex> guard(lock); period=0; }
    void rest() { for(int n=0;n<50 && !stop;++n) Sleep(10); }
    void run() {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
        while(!stop) {
            const HMONITOR current=monitor;
            auto output=current?find(current):Microsoft::WRL::ComPtr<IDXGIOutput>{};
            MONITORINFOEXW info{};
            info.cbSize=sizeof(info);
            DEVMODEW mode{};
            mode.dmSize=sizeof(mode);
            if(!output || !GetMonitorInfoW(current,&info) ||
               !EnumDisplaySettingsW(info.szDevice,ENUM_CURRENT_SETTINGS,&mode) || mode.dmDisplayFrequency<30) { rest(); continue; }
            RefreshEstimate estimate(1e9/mode.dmDisplayFrequency);
            while(!stop && monitor==current && SUCCEEDED(output->WaitForVBlank()) && estimate.add(PaceClock::now())) {
                std::lock_guard<std::mutex> guard(lock);
                last=estimate.edge;
                period=estimate.settled()?estimate.period:0;
            }
            forget();
            rest();
        }
    }
public:
    Refresh()=default;
    Refresh(const Refresh&)=delete;
    ~Refresh() { stop=true; if(worker.joinable()) worker.join(); }
    void follow(HWND window) {
        monitor=MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
        if(!worker.joinable()) worker=std::thread(&Refresh::run,this);
    }
    // How far an image shown at this time is from the middle of a refresh.
    // That is the place where neither early nor late images change slots.
    // False while the display is unknown or no multiple of the 60 Hz tick.
    bool offset(PaceClock::time_point when,double& ns,double& hz) {
        std::lock_guard<std::mutex> guard(lock);
        if(!period) return false;
        hz=1e9/period;
        const double ratio=hz/60;
        if(std::round(ratio)<1 || std::abs(ratio/std::round(ratio)-1)>.003) return false;
        const double phase=std::chrono::duration<double,std::nano>(when-last).count()/period;
        ns=(phase-std::floor(phase)-.5)*period;
        return true;
    }
};

// Hands finished images to the display at even times while the next one is
// being simulated. Holds one image, so the caller waits if it gets ahead.
class Presenter {
    std::mutex lock;
    std::condition_variable changed;
    IDXGISwapChain* chain=nullptr;
    PaceClock::time_point due{};
    bool pending=false, quit=false, failed=false, each=false;
    UINT shownId=0;
    unsigned shownCount=0, lateCount=0, refreshId=0, refreshCount=0;
    std::thread worker;

    void run() {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_HIGHEST);
        PreciseWait wait;
        std::unique_lock<std::mutex> guard(lock);
        for(;;) {
            changed.wait(guard,[&]{return pending || quit;});
            if(quit && !pending) return;
            auto* const target=chain;
            const auto when=due;
            const UINT interval=each?1:0;
            guard.unlock();
            const bool late=PaceClock::now()>when+std::chrono::microseconds(300);
            wait.until(when);
            const bool ok=SUCCEEDED(target->Present(interval,0));
            DXGI_FRAME_STATISTICS stats{};
            const bool known=SUCCEEDED(target->GetFrameStatistics(&stats));
            guard.lock();
            failed|=!ok;
            lateCount+=late;
            if(known && stats.PresentCount!=shownId) {
                // Images may pass between two looks. Count them all.
                if(shownId) shownCount+=std::min(stats.PresentCount-shownId,8u);
                if(refreshId) refreshCount+=std::min(stats.PresentRefreshCount-refreshId,64u);
                shownId=stats.PresentCount; refreshId=stats.PresentRefreshCount;
            }
            pending=false;
            changed.notify_all();
        }
    }
public:
    Presenter()=default;
    Presenter(const Presenter&)=delete;
    ~Presenter() {
        { std::lock_guard<std::mutex> guard(lock); quit=true; }
        changed.notify_all();
        if(worker.joinable()) worker.join();
    }
    // With everyRefresh no image can replace the one before it. That needs a
    // clock that runs at the display's own rate.
    void submit(IDXGISwapChain* target,PaceClock::time_point when,bool everyRefresh) {
        if(!worker.joinable()) worker=std::thread(&Presenter::run,this);
        { std::lock_guard<std::mutex> guard(lock); chain=target; due=when; each=everyRefresh; pending=true; }
        changed.notify_all();
    }
    // Returns false when an image could not be presented.
    bool finish() {
        if(!worker.joinable()) return true;
        std::unique_lock<std::mutex> guard(lock);
        changed.wait(guard,[&]{return !pending;});
        return !failed;
    }
    // Images the display took, the refreshes that passed, and late images.
    void report(unsigned& shown,unsigned& refreshes,unsigned& late) {
        std::lock_guard<std::mutex> guard(lock);
        shown=shownCount; refreshes=refreshCount; late=lateCount;
        shownCount=refreshCount=lateCount=0;
    }
};
}

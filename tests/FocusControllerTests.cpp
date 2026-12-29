#include "../core/FocusController.h"
#include <cstdlib>
#include <iostream>
#include <vector>
#include <string>
HWND const game = reinterpret_cast<HWND>(1);
HWND const editor = reinterpret_cast<HWND>(2);
HWND const third = reinterpret_cast<HWND>(3);
int checks=0;
void Check(bool v,const char* label) { ++checks; if(!v){std::cerr<<label<<'\n';std::exit(1);} }
struct Fake : FocusPlatform
{
    HWND foreground=editor;
    bool valid=true, failUp=false, failNotify=false, failDown=false;
    bool switchDuringNotify=false, clipUnavailable=false;
    int deadlines=0;
    int releases=0, tracks=0, untracks=0;
    ULONGLONG now = 0;
    ULONGLONG Now() override { return now; }
    std::vector<std::string> events;
    HWND Foreground() override {return foreground;}
    bool Valid(HWND w) override {return w==game && valid;}
    bool PrepareBackground(HWND w,bool periodic) override {
        if(periodic) ++deadlines;
        return w==game && !clipUnavailable;
    }
    bool Notify(HWND w,bool active) override {
        Check(w==game,"notification target"); events.push_back(active?"active":"inactive");
        if (switchDuringNotify) foreground=third;
        return !failNotify;
    }
    bool SuspendForReturn(HWND w) override {
        Check(w==game && foreground==game,"repair only targets foreground game");
        events.push_back("suspend"); return !failNotify;
    }
    bool Key(HWND w,bool down) override {
        Check(w==game,"key target"); events.push_back(down?"down":"up"); return !(down?failDown:failUp);
    }
    void Track(HWND) override {++tracks;}
    void Guard(HWND w) override {if(foreground!=w) ++releases;}
    void Untrack() override {++untracks;}
};
void Settle(FocusController& c, Fake& f) { f.now += 1000; for(int i=0;i<12;++i)c.Tick(false); }
#include "MessageTransportTests.h"

bool Retry(FocusController& c, Fake& f)
{
    Check(c.Begin(game,true),"start with ordinary F");
    f.now+=30; c.Tick(true);
    Check(f.events.back()=="up" && c.CanPulse(),"plain F completed");
    f.now+=500;
    return c.Begin(game,true);
}
void TestCursor()
{
    using namespace CursorGuard;
    RECT client{0,0,1920,1080}, window{-8,-31,1928,1088};
    RECT center{960,540,961,541}, unrelated{1,2,500,400};
    Sample left{{-820,350},31,100}, right{{2750,400},31,100}, jump{{960,540},31,130};
    Check(GameClip(center,client,window) && GameClip(window,client,window),"game center and window clips");
    Check(!GameClip(unrelated,client,window),"leave unrelated clips alone");
    Check(ForcedMove(left,jump,client,window,nullptr),"snap from left display");
    Check(ForcedMove(right,jump,client,window,&center),"snap from right display");
    Check(ForcedMove(left,{{0,350},31,130},client,window,&client),"left edge clamp");
    Check(ForcedMove(right,{{1919,400},31,130},client,window,&client),"right edge clamp");
    Check(!ForcedMove(left,{{0,350},31,130},client,window,nullptr),"edge alone is not a clamp");
    Check(!ForcedMove(left,{{0,351},31,130},client,window,&client),"different clamp coordinate");
    Check(!ForcedMove(left,{{960,540},32,130},client,window,&center),"physical input wins");
    Check(!ForcedMove(left,{{960,540},31,201},client,window,nullptr),"stale point ignored");
    Check(ForcedMove({{25,25},31,110},jump,client,window,nullptr),"center jump from overlapping app is a candidate");
    Check(!ForcedMove({{25,25},30,110},jump,client,window,nullptr),"real movement over game wins");
    Check(!ForcedMove({{959,540},31,110},jump,client,window,nullptr),"small movement near center ignored");
    Check(!ForcedMove(left,{{930,510},31,130},client,window,nullptr),"ordinary motion ignored");
}

int main()
{
    TestCursor();
    {
        Fake f; FocusController c(f);
        for(int i=0;i<10;++i) {
            Check(c.Begin(game,false),"changing dialogue still gets F");
            f.now+=30; c.Tick(true);
        }
        f.clipUnavailable=true; c.Begin(game,true); c.Stop();
        Check(f.events.size()==22 && f.releases==0 && !c.Busy(),"no synthetic focus without a valid clip snapshot");
        for(auto& e:f.events) Check(e=="down" || e=="up","key only");
    }
    for (bool switchApps : {false,true}) {
        Fake f; FocusController c(f);
        for(int i=0;i<30;++i) {
            if(switchApps) f.foreground=(i%2)?editor:third;
            Check(c.Begin(game,false),"moving subtitles still get one pulse per positive sample");
            f.now+=30; c.Tick(true);
            Check(f.deadlines==(i+1)/3,"assisted attempt on third changing sample, even across app switches");
            f.now+=470; c.Tick(true);
        }
        Check(f.events.size()==80,"30 key pairs with 10 bounded activation pairs");
        c.Stop(); Settle(c,f);
        const auto n=f.events.size();
        f.now+=60000; c.Tick(false);
        Check(f.events.size()==n,"end never generates a delayed F");
    }
    {
        Fake f; FocusController c(f); c.Begin(game,false);
        f.now=30; c.Tick(true); f.now=999; c.Begin(game,false);
        Check(!f.deadlines,"no early assisted input on changing samples");
        f.now=1050; c.Tick(false);
        Check(!f.deadlines && f.events.back()=="up","end candidate cancels deadline");
        f.now+=10000; c.Tick(true);
        Check(f.events.size()==4,"a timer alone cannot deliver a retry");
        Check(c.Begin(game,false) && !f.deadlines,"fresh dialogue starts with a plain key");
        c.Stop();
    }
    {
        Fake f; f.foreground=game; FocusController c(f); Retry(c,f); c.Stop();
        Check(f.events==std::vector<std::string>{"down","up","down","up"} && !f.releases,"foreground stays key only");
    }
    {
        Fake f; FocusController c(f); Retry(c,f);
        f.now+=29; c.Tick(true); Check(c.State()==FocusController::Phase::KeyDown,"minimum hold");
        f.now+=1; c.Tick(true);
        Check(c.State()==FocusController::Phase::Ready && f.events==std::vector<std::string>{"down","up","active","down","up","inactive"},
              "restore immediately after key-up without waiting for OCR stop");
        c.Begin(game,true); c.Stop(); Settle(c,f);
        Check(f.events.size()==8 && f.events.back()=="up" && !c.Busy(),"no consecutive activations on static dialogue");
    }
    {
        Fake f; FocusController c(f); Retry(c,f); f.foreground=game; c.Stop();
        Check(f.events.back()=="active","user returned during pulse");
        f.foreground=third; c.Tick(false); Settle(c,f);
        Check(f.events.size()==6 && f.foreground==third,"no delayed activation on app switch");
    }
    {
        Fake f; FocusController c(f); c.Begin(game,false); f.now=30; c.Tick(true);
        f.foreground=third; c.Begin(game,true); c.Tick(false);
        Check(f.events.size()==4 && !c.Busy(),"changing foreground requires a new plain attempt");
    }
    {
        Fake f;FocusController c(f);Retry(c,f);f.failUp=true;c.Stop();
        Check(!c.CanPulse() && f.events.back()=="up","failed release blocks new down/deactivation");
        f.failUp=false;c.Tick(false);Settle(c, f);Check(!c.Busy(),"release retry finishes");
    }
    {
        Fake f;f.failDown=true;FocusController c(f);Check(!c.Begin(game,false),"down failure");Settle(c, f);
        Check(f.events==std::vector<std::string>{"down","up"},"uncertain down gets release");
    }
    {
        Fake f;f.failNotify=true;FocusController c(f);Check(!Retry(c,f),"activation failure");
        Check(!c.CanPulse(),"partial activation needs cleanup");f.failNotify=false;c.Tick(false);Settle(c, f);
        Check(!c.Busy(),"partial activation cleanup");
    }
    {
        Fake f;FocusController c(f);Retry(c,f);f.valid=false;c.Tick(true);
        Check(!c.Busy() && f.untracks==1,"destroyed game releases ownership");
    }
    {
        Fake f; FocusController c(f); Retry(c,f);
        f.failNotify=true; f.switchDuringNotify=true; f.now+=30; c.Tick(true);
        Check(!c.CanPulse() && f.events.back()=="inactive","failed restore blocks pulses");
        f.failNotify=false; c.Tick(false);
        Check(f.events[f.events.size()-2]=="inactive","restore retry does not repeat key-up");
        Settle(c,f);
    }
    {
        Fake f; FocusController c(f); Retry(c,f); c.Tick(false);
        Check(c.State()==FocusController::Phase::Settling && f.events.back()=="inactive","immediate stop releases before hold deadline");
        const auto n=f.events.size();
        for(int i=0;i<100;++i)c.Tick(false);
        f.now+=999; c.Tick(false); Check(c.Busy(),"one second of guard time");
        f.now+=1; c.Tick(false); c.Stop();
        Check(f.events.size()==n,"late guard never replays focus messages");
        Check(c.State()==FocusController::Phase::AwaitingReturn && !c.Busy(),"stopped session watches later return without blocking start");
        const auto count=f.events.size(); const auto clips=f.releases;
        f.now+=60000; c.Tick(false);
        Check(f.events.size()==count && f.releases==clips,"late background wait neither notifies nor changes cursor clip");
        f.foreground=game; c.Tick(false); f.now+=99; c.Tick(false);
        Check(f.events.size()==count,"wait for stable real foreground");
        f.now+=1; c.Tick(false); Check(f.events.back()=="suspend" && c.Busy(),"first return releases stale internal input state");
        f.now+=99; c.Tick(false); Check(f.events.back()=="suspend","engine frame gap before reacquisition");
        f.now+=1; c.Tick(false);
        Check(f.events.back()=="active" && c.State()==FocusController::Phase::Idle,"reactivate after frame gap without another AltTab");
        const auto repaired=f.events.size(); f.now+=60000; c.Tick(false);
        Check(f.events.size()==repaired,"repair runs once and stops watching");
    }
    {
        Fake f; FocusController c(f); Retry(c,f);
        f.now+=30; c.Tick(true); c.Stop(); Settle(c,f);
        Check(c.State()==FocusController::Phase::AwaitingReturn,"background retry and stop also watches return");
        f.foreground=game; c.Tick(false); f.now+=100; c.Tick(false);
        f.foreground=third; f.now+=100; c.Tick(false);
        Check(f.events.back()=="inactive" && c.State()==FocusController::Phase::AwaitingReturn,"AltTab during repair respects new foreground and rearms");
        f.valid=false; c.Tick(false); Check(c.State()==FocusController::Phase::Idle,"game closure discards pending repair");
    }
    {
        // Returning early must work both during dialogue and during cleanup.
        for (bool ended : {false,true}) {
            Fake f; FocusController c(f); Retry(c,f);
            f.now+=30; c.Tick(true);
            if(ended) c.Stop();
            const auto n=f.events.size();
            f.foreground=game; f.now+=50;
            Check(!c.CanPulse(),"block extra F during first return");
            c.Tick(!ended); f.now+=100; c.Tick(!ended);
            Check(f.events.back()=="suspend","first return resets stale input before settling expires");
            f.now+=100; c.Tick(!ended);
            Check(c.State()==FocusController::Phase::Idle && f.events.back()=="active","one return restores game controls");
            f.now+=2000; c.Tick(false);
            Check(f.events.size()==n+2,"no extra F or second repair after return");
        }
    }
    {
        Fake f; FocusController c(f); Retry(c,f); c.Stop(); Settle(c,f);
        Check(c.Begin(game,false),"resume after brief pause with a plain key");
        c.Stop(); Settle(c,f);
        Check(c.State()==FocusController::Phase::AwaitingReturn,"plain restart preserves earlier repair");
    }
    {
        Fake f; FocusController c(f); Retry(c,f); c.Stop(); Settle(c,f);
        Check(c.CanPulse() && Retry(c,f),"explicit background restart can replace pending return watch");
        c.Stop(); Settle(c,f); f.foreground=game;
        Check(!c.CanPulse(),"new input waits for outstanding foreground repair");
        c.Tick(false); f.now+=100; c.Tick(false); f.failNotify=true; f.now+=100; c.Tick(false);
        Check(c.Busy(),"failed reacquisition cannot silently discard pending recovery");
        f.failNotify=false; c.Tick(false); Check(!c.Busy(),"reacquisition retry completes");
    }
    TransportTest::Run();
    std::cout<<"PASS: "<<checks<<" targeted-message checks; no foreground or system-input API exists in controller.\n";
}

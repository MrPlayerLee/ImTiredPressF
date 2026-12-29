#pragma once
#include "../core/TargetWindowInput.h"
#include <thread>
#include <atomic>
#include <mutex>
#pragma comment(lib, "user32.lib")

// A private hidden window, not the real game or editor. Run the production
// transport across threads and inspect the messages actually received.
namespace TransportTest
{
    std::mutex gate;
    std::vector<UINT> received;
    std::atomic<HWND> window{nullptr};
    std::atomic<HWND> otherWindow{nullptr};
    std::atomic<DWORD> downDelay{0};
    // Drive the actual Win32 message path without manipulating the desktop pointer.
    struct MovingPointer
    {
        static inline bool dragging = false;
        static inline LONG x = 0;
        static inline DWORD tick = 100;
        static bool MouseBusy() { return dragging; }
        static bool ReadCursor(CursorGuard::Sample& sample)
        {
            ++tick;
            sample = {{++x, 85}, tick, tick};
            return true;
        }
        static bool GetClip(RECT* clip)
        {
            const LONG left=GetSystemMetrics(SM_XVIRTUALSCREEN), top=GetSystemMetrics(SM_YVIRTUALSCREEN);
            *clip={left,top,left+GetSystemMetrics(SM_CXVIRTUALSCREEN),top+GetSystemMetrics(SM_CYVIRTUALSCREEN)};
            return true;
        }
        static bool RestoreClip(const RECT*) { Check(false,"unexpected change to mouse clip"); return false; }
        static bool Move(LONG,LONG) { Check(false,"unexpected cursor reposition"); return false; }
    };
    struct ConfinedPointer : MovingPointer
    {
        static inline RECT original{310,40,450,180}, current=original;
        static inline int restored=0;
        static bool GetClip(RECT* clip) { *clip=current; return true; }
        static bool RestoreClip(const RECT* area)
        {
            Check(area && EqualRect(area,&original),"restore exact external clip without unconfined interval");
            current=*area; ++restored; return true;
        }
    };
    LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
    {
        if (message == WM_KEYDOWN) Sleep(downDelay.exchange(0));
        if (message == WM_CANCELMODE || message == WM_ACTIVATEAPP || message == WM_NCACTIVATE || message == WM_ACTIVATE || message == WM_SETFOCUS || message == WM_KILLFOCUS ||
            message == WM_KEYDOWN || message == WM_KEYUP)
        {
            std::lock_guard<std::mutex> lock(gate);
            received.push_back(message);
            // Emulate the game's internal handling without DefWindowProc changing focus.
            return 0;
        }
        if (message == WM_CLOSE) { DestroyWindow(hwnd); return 0; }
        if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(hwnd,message,wp,lp);
    }
    void Run()
    {
        std::thread receiver([] {
            WNDCLASSW wc{}; wc.lpfnWndProc=Proc; wc.hInstance=GetModuleHandleW(nullptr);
            wc.lpszClassName=L"ImTiredPressF_PrivateTransportTest";
            RegisterClassW(&wc);
            otherWindow=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Other private test",
                                  WS_OVERLAPPED,0,0,200,200,nullptr,nullptr,wc.hInstance,nullptr);
            window=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Private test",
                                  WS_OVERLAPPED,0,0,200,200,nullptr,nullptr,wc.hInstance,nullptr);
            MSG msg{};
            while(GetMessageW(&msg,nullptr,0,0)>0) DispatchMessageW(&msg);
        });
        for(int i=0;i<200 && !window.load();++i) Sleep(10);
        HWND target=window.load(); Check(target!=nullptr,"private test window created");
        HWND before=GetForegroundWindow();
        const wchar_t* error=nullptr;
        TargetWindowInput transport(error);
        {
            std::lock_guard<std::mutex> lock(gate); received.clear();
        }
        {
            FocusController controller(transport);
            Check(controller.Begin(target,true),"production first pulse");
            controller.Stop();
            std::lock_guard<std::mutex> lock(gate);
            Check(received==std::vector<UINT>{WM_KEYDOWN,WM_KEYUP},"first F has no synthetic focus messages");
            received.clear();
        }
        for (DWORD delay : {130u,275u})
        {
            FocusController controller(transport);
            downDelay=delay;
            Check(controller.Begin(target,false)==(delay<200),"bounded wait for a slow background frame");
            controller.Stop();
            std::lock_guard<std::mutex> lock(gate);
            Check(received==std::vector<UINT>{WM_KEYDOWN,WM_KEYUP},"late response never duplicates the key press");
            received.clear();
        }
        {
            WindowInput<ConfinedPointer> confined(error);
            FocusController controller(confined);
            Check(controller.Begin(target,false),"confined first key");
            Sleep(40);
            controller.Tick(true);
            Check(controller.Begin(target,true),"confined background activation");
            Check(ConfinedPointer::restored==0,"existing clip remains untouched");
            Check(GetWindowRect(target,&ConfinedPointer::current)!=FALSE,"simulate delayed game clip");
            confined.Guard(target);
            Check(ConfinedPointer::restored==1,"game clip replaced with prior app rectangle");
            ConfinedPointer::current={315,45,420,160};
            confined.Guard(target);
            GetWindowRect(target,&ConfinedPointer::current);
            controller.Stop();
            Check(ConfinedPointer::restored==1,"a new external clip revokes the old baseline");
            std::lock_guard<std::mutex> lock(gate);
            Check(received.size()==11 && received[2]==WM_ACTIVATE && received[4]==WM_KEYDOWN &&
                  received.back()==WM_KILLFOCUS,"external clip permits one targeted retry and cleanup");
            received.clear();
        }
        for (LONG x : {-900L, 40L, 2600L})
        {
            MovingPointer::x=x;
            MovingPointer::dragging=x==2600;
            WindowInput<MovingPointer> moving(error);
            FocusController controller(moving);
            Check(controller.Begin(target,false),"initial key during mouse movement");
            Sleep(40);
            controller.Tick(true);
            Check(controller.Begin(target,true),"assisted F without an idle gap");
            controller.Tick(false); // End detection while the key is held.
            controller.Stop();
            controller.Tick(false);
            Check(GetForegroundWindow()==before,"moving mouse leaves foreground unchanged");
            Check(MovingPointer::dragging || MovingPointer::x>x+1,"continuous fresh pointer samples");
            std::lock_guard<std::mutex> lock(gate);
            Check(received==std::vector<UINT>{WM_KEYDOWN,WM_KEYUP,WM_ACTIVATE,WM_SETFOCUS,
                WM_KEYDOWN,WM_KEYUP,WM_CANCELMODE,WM_ACTIVATEAPP,WM_NCACTIVATE,WM_ACTIVATE,WM_KILLFOCUS},
                "motion and dragging permit retry, then end releases F exactly once");
            received.clear();
        }
        Check(transport.Notify(target,true),"real activation message delivery");
        Check(transport.Key(target,true),"real key-down delivery");
        Check(transport.Key(target,false),"real key-up delivery");
        Check(transport.Notify(target,false),"real deactivation message delivery");
        {
            std::lock_guard<std::mutex> lock(gate);
            Check(received==std::vector<UINT>{WM_ACTIVATE,WM_SETFOCUS,WM_KEYDOWN,WM_KEYUP,WM_ACTIVATE,WM_KILLFOCUS},
                  "real cross-thread message ordering");
        }
        Check(GetForegroundWindow()==before,"production transport does not switch foreground");
        {
            std::lock_guard<std::mutex> lock(gate); received.clear();
        }
        Check(transport.Restore(target), "restore real background activation state");
        {
            std::lock_guard<std::mutex> lock(gate);
            Check(received == std::vector<UINT>{WM_CANCELMODE, WM_ACTIVATEAPP, WM_NCACTIVATE, WM_ACTIVATE, WM_KILLFOCUS},
                  "complete background cleanup notification order");
        }
        Check(GetForegroundWindow()==before,"cleanup preserves foreground");
        Check(!transport.SuspendForReturn(target),"never suspend a nonforeground window for return repair");
        transport.Track(target);
        Check(transport.Valid(target),"tracked target retains identity");
        Check(!transport.Valid(otherWindow.load()),"another live HWND is not the tracked target");
        Check(!transport.Key(otherWindow.load(),true),"reject input to another HWND");
        Check(transport.LastSendError()==ERROR_INVALID_WINDOW_HANDLE,"record invalid-target diagnostic");
        transport.Untrack();
        PostMessageW(target,WM_CLOSE,0,0);
        receiver.join();
        std::cout<<"PASS: production Win32 transport, private HWND targeting and message order.\n";
    }
}

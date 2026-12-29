#pragma once
#include "../shared/Diagnostics.h"
#include "FocusController.h"
#include "CursorGuard.h"
template<class Pointer>
class WindowInput final : public FocusPlatform
    {
    public:
        explicit WindowInput(const wchar_t*& error) : inputError(error) {}
        ~WindowInput() override { Untrack(); }
        HWND Foreground() override { return GetForegroundWindow(); }
        bool Valid(HWND w) override
        {
            if (!w || !IsWindow(w)) return false;
            if (!tracked) return true;
            DWORD pid = 0;
            DWORD tid = GetWindowThreadProcessId(w, &pid);
            return w == target && targetPid && targetTid &&
                   pid == targetPid && tid == targetTid &&
                   (!process || WaitForSingleObject(process, 0) == WAIT_TIMEOUT);
        }
        bool Send(HWND w, UINT message, WPARAM wp, LPARAM lp)
        {
            if (!Valid(w))
            {
                lastSendError = ERROR_INVALID_WINDOW_HANDLE;
                inputError = L"상태 : 대상 창 변경 또는 종료 - 입력 중지";
                return false;
            }
            DWORD_PTR result = 0;
            SetLastError(ERROR_SUCCESS);
            // Allow a slow background frame. Never retry a timed-out down
            // here: the window may already have processed the message.
            bool ok = SendMessageTimeoutW(w, message, wp, lp,
                SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 200, &result) != 0;
            lastSendError = ok ? ERROR_SUCCESS : GetLastError();
            if (!ok) ReportFailure(message, wp, lastSendError);
            if (!ok) inputError = L"상태 : 게임 메시지 응답 실패 / 정리 재시도";
            return ok;
        }
        DWORD LastSendError() const { return lastSendError; }
        bool Notify(HWND w, bool active) override
        {
            // Recheck before deactivation: never deliberately deactivate a
            // game that the user has brought to the foreground.
            if (!active && Foreground() == w) active = true;
            HWND other = Foreground();
            bool ok = Send(w, WM_ACTIVATE, active ? WA_ACTIVE : WA_INACTIVE,
                           reinterpret_cast<LPARAM>(other == w ? nullptr : other));
            if (!ok) return false;
            if (!active && Foreground() == w)
                return Notify(w, true);
            return Send(w, active ? WM_SETFOCUS : WM_KILLFOCUS,
                        reinterpret_cast<WPARAM>(other == w ? nullptr : other), 0);
        }
        bool Restore(HWND w) override
        {
            // Reconcile app activation as well as keyboard/window focus. Merely
            // sending WM_KILLFOCUS leaves some engines internally activated.
            // Never attach input queues, switch foreground or synthesize Alt/Tab.
            const HWND foreground = Foreground();
            const bool active = foreground == w;
            if (!active) lastOther = foreground;
            const HWND other = active ? lastOther : foreground;
            const DWORD otherThread = other && other != w && IsWindow(other) ?
                GetWindowThreadProcessId(other, nullptr) : 0;
            if (!active && !Send(w, WM_CANCELMODE, 0, 0)) return false;
            if (Foreground() != foreground) return false;
            if (!Send(w, WM_ACTIVATEAPP, active ? TRUE : FALSE, otherThread)) return false;
            if (Foreground() != foreground) return false;
            if (!Send(w, WM_NCACTIVATE, active ? TRUE : FALSE, 0)) return false;
            if (Foreground() != foreground) return false;
            if (!Notify(w, active)) return false;
            // A concurrent Alt+Tab makes this attempt incomplete; the timer
            // retries against the new foreground instead of accepting stale state.
            return Foreground() == foreground;
        }
        bool SuspendForReturn(HWND w) override
        {
            // Only the genuinely foreground game is eligible. This intentionally
            // resets its internal input state; it does not move OS foreground,
            // attach threads, inject code, or synthesize keyboard/mouse input.
            const auto sendIfForeground = [&](UINT message, WPARAM wp) {
                return Foreground() == w && Send(w, message, wp, 0) && Foreground() == w;
            };
            return sendIfForeground(WM_KILLFOCUS, 0) &&
                   sendIfForeground(WM_ACTIVATE, WA_INACTIVE) &&
                   sendIfForeground(WM_ACTIVATEAPP, FALSE);
        }
        bool Key(HWND w, bool down) override
        {
            const ULONG scan = MapVirtualKeyW('F', MAPVK_VK_TO_VSC);
            const ULONG bits = 1u | (scan << 16) | (down ? 0u : 0xC0000000u);
            return Send(w, down ? WM_KEYDOWN : WM_KEYUP, 'F', static_cast<LPARAM>(bits));
        }
        void Track(HWND w) override
        {
            Untrack();
            tracked = true;
            target = w;
            targetTid = GetWindowThreadProcessId(w, &targetPid);
            if (targetTid && targetPid)
                // Some targets deny process access. PID/TID checks remain
                // active even when an optional lifetime handle is unavailable.
                process = OpenProcess(SYNCHRONIZE, FALSE, targetPid);
            lastOther = Foreground();
            if (lastOther == w) lastOther = nullptr;
        }
        bool PrepareBackground(HWND w, bool periodic) override
        {
            Guard(w);
            owner = nullptr;
            const HWND foreground = Foreground();
            if (!foreground || foreground == w || !Valid(w)) return false;
            if (!Pointer::GetClip(&baseline) || IsRectEmpty(&baseline))
            {
                ITPF_DIAG("input.background skipped clip unavailable", GetLastError());
                return false;
            }
            // Preserve a deliberate restriction. A confined pointer in the
            // foreground app should not prevent a message to the game.
            desktop = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
            desktop.right = desktop.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
            desktop.bottom = desktop.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
            confined = !EqualRect(&desktop, &baseline);
            if (Foreground() != foreground) return false;
            if (periodic) { ITPF_DIAG("input.background short activation reason=deadline", 0); }
            else { ITPF_DIAG("input.background short activation reason=unchanged", 0); }
            owner = foreground;
            armedAt = Now();
            // Pointer activity affects only permission to undo a warp. Never
            // wait for idle time or a button release before sending F.
            havePoint = !Pointer::MouseBusy() && Pointer::ReadCursor(previous);
            return true;
        }
        void Guard(HWND w) override
        {
            if (!owner) return;
            if (!tracked || Foreground() != owner || !Valid(w) || Now() - armedAt > 2000)
            { owner = nullptr; return; }
            RECT clip{}, window{}, client{};
            CursorGuard::Sample sample;
            if (!Pointer::GetClip(&clip) || !GetWindowRect(w, &window) ||
                !GetClientRect(w, &client) || IsRectEmpty(&client))
            { havePoint = false; return; }
            const bool haveSample = !Pointer::MouseBusy() && Pointer::ReadCursor(sample);
            POINT origin{};
            if (!ClientToScreen(w, &origin)) { havePoint = false; return; }
            OffsetRect(&client, origin.x, origin.y);
            const bool restricted = !EqualRect(&clip, &baseline);
            if (restricted)
            {
                RECT check{};
                // Drop the old baseline if the foreground app released or
                // changed its own restriction. Never restore it on a later tick.
                if (EqualRect(&clip, &desktop) || !CursorGuard::GameClip(clip, client, window))
                { owner = nullptr; return; }
                if (!Pointer::GetClip(&check) || !EqualRect(&clip, &check) || Foreground() != owner)
                { havePoint = false; return; }
                if (!Pointer::RestoreClip(confined ? &baseline : nullptr))
                {
                    ITPF_DIAG("input.background clip restore failed", GetLastError());
                    havePoint = false;
                    return;
                }
                if (confined) { ITPF_DIAG("input.background previous clip restored", 0); }
                else { ITPF_DIAG("input.background game clip released", 0); }
            }
            if (!haveSample) { havePoint = false; return; }
            if (havePoint && CursorGuard::ForcedMove(previous, sample, client, window,
                                                     restricted ? &clip : nullptr))
            {
                // Check again immediately before touching the shared pointer.
                CursorGuard::Sample check;
                RECT current{};
                // A window covering the game can own the original point
                // even though it lies within the game's screen rectangle.
                const bool covered = !PtInRect(&window, previous.point) ||
                    GetAncestor(WindowFromPoint(previous.point), GA_ROOT) == owner;
                if (covered && Pointer::GetClip(&current) && EqualRect(&current, &baseline) &&
                    Pointer::ReadCursor(check) && check.inputTime == sample.inputTime &&
                    check.time - previous.time <= 100 && check.point.x == sample.point.x &&
                    check.point.y == sample.point.y && Foreground() == owner && !Pointer::MouseBusy() &&
                    Pointer::Move(previous.point.x, previous.point.y))
                {
                    sample.point = previous.point;
                    ITPF_DIAG("input.background cursor jump restored", 0);
                }
            }
            previous = sample;
            havePoint = true;
        }
        void Untrack() override
        {
            if (process) CloseHandle(process);
            process = nullptr;
            target = nullptr;
            targetPid = targetTid = 0;
            tracked = false;
            owner = nullptr;
        }
    private:
        static void ReportFailure(UINT message, WPARAM wp, DWORD code)
        {
            // Rate-limit each stage independently. A focus failure should
            // never hide a failed key release in the same diagnostic interval.
            switch (message)
            {
            case WM_KEYDOWN: ITPF_DIAG("input.SendMessageTimeout WM_KEYDOWN", code); break;
            case WM_KEYUP: ITPF_DIAG("input.SendMessageTimeout WM_KEYUP", code); break;
            case WM_SETFOCUS: ITPF_DIAG("input.SendMessageTimeout WM_SETFOCUS", code); break;
            case WM_KILLFOCUS: ITPF_DIAG("input.SendMessageTimeout WM_KILLFOCUS", code); break;
            case WM_ACTIVATE:
                if (wp == WA_INACTIVE) { ITPF_DIAG("input.SendMessageTimeout WA_INACTIVE", code); }
                else { ITPF_DIAG("input.SendMessageTimeout WA_ACTIVE", code); }
                break;
            case WM_ACTIVATEAPP: ITPF_DIAG("input.SendMessageTimeout WM_ACTIVATEAPP", code); break;
            case WM_NCACTIVATE: ITPF_DIAG("input.SendMessageTimeout WM_NCACTIVATE", code); break;
            case WM_CANCELMODE: ITPF_DIAG("input.SendMessageTimeout WM_CANCELMODE", code); break;
            }
        }
        const wchar_t*& inputError;
        HWND target = nullptr;
        DWORD targetPid = 0, targetTid = 0;
        HANDLE process = nullptr;
        DWORD lastSendError = ERROR_SUCCESS;
        HWND owner = nullptr;
        HWND lastOther = nullptr;
        RECT baseline{}, desktop{};
        CursorGuard::Sample previous{};
        ULONGLONG armedAt = 0;
        bool tracked = false, havePoint = false, confined = false;
};

using TargetWindowInput = WindowInput<CursorGuard::DesktopPointer>;

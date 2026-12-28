#pragma once
#include "../shared/Diagnostics.h"
#include "FocusController.h"
#include "CursorGuard.h"
class TargetWindowInput final : public FocusPlatform
    {
    public:
        explicit TargetWindowInput(const wchar_t*& error) : inputError(error) {}
        ~TargetWindowInput() override { Untrack(); }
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
            bool ok = SendMessageTimeoutW(w, message, wp, lp,
                SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT, 100, &result) != 0;
            lastSendError = ok ? ERROR_SUCCESS : GetLastError();
            if (!ok) { ITPF_DIAG("input.SendMessageTimeout",lastSendError); }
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
        bool PrepareBackground(HWND w) override
        {
            Guard(w);
            owner = nullptr;
            const HWND foreground = Foreground();
            if (!foreground || foreground == w || !Valid(w) || MouseBusy() ||
                !GetClipCursor(&baseline) || !ReadCursor(previous) ||
                CursorGuard::RecentInput(previous)) return false;
            // Never override a deliberate restriction in another application.
            RECT desktop{GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
            desktop.right = desktop.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
            desktop.bottom = desktop.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
            if (!EqualRect(&desktop, &baseline) || Foreground() != foreground) return false;
            ITPF_DIAG("input.background short activation", 0);
            if (!ReadCursor(previous) || CursorGuard::RecentInput(previous) || MouseBusy()) return false;
            owner = foreground;
            havePoint = true;
            armedAt = previous.time;
            return true;
        }
        void Guard(HWND w) override
        {
            if (!owner) return;
            if (!tracked || Foreground() != owner || !Valid(w) || Now() - armedAt > 2000)
            { owner = nullptr; return; }
            RECT clip{}, window{}, client{};
            CursorGuard::Sample sample;
            if (!GetClipCursor(&clip) || !GetWindowRect(w, &window) ||
                !GetClientRect(w, &client) || IsRectEmpty(&client) || !ReadCursor(sample))
            { havePoint = false; return; }
            POINT origin{};
            if (!ClientToScreen(w, &origin)) { havePoint = false; return; }
            OffsetRect(&client, origin.x, origin.y);
            const bool restricted = !EqualRect(&clip, &baseline);
            if (restricted)
            {
                RECT check{};
                if (!CursorGuard::GameClip(clip, client, window) || Foreground() != owner ||
                    !GetClipCursor(&check) || !EqualRect(&clip, &check) || !ClipCursor(nullptr))
                { havePoint = false; return; }
                ITPF_DIAG("input.background game clip released", 0);
            }
            const bool busy = MouseBusy();
            if (!busy && havePoint && CursorGuard::ForcedMove(previous, sample, client, window,
                                                              restricted ? &clip : nullptr))
            {
                // Check again immediately before touching the shared pointer.
                CursorGuard::Sample check;
                RECT current{};
                if (GetClipCursor(&current) && EqualRect(&current, &baseline) &&
                    ReadCursor(check) && check.inputTime == sample.inputTime &&
                    check.time - previous.time <= 100 && check.point.x == sample.point.x &&
                    check.point.y == sample.point.y && Foreground() == owner && !MouseBusy() &&
                    SetCursorPos(previous.point.x, previous.point.y))
                {
                    sample.point = previous.point;
                    ITPF_DIAG("input.background cursor jump restored", 0);
                }
            }
            previous = sample;
            havePoint = !busy;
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
        const wchar_t*& inputError;
        HWND target = nullptr;
        DWORD targetPid = 0, targetTid = 0;
        HANDLE process = nullptr;
        DWORD lastSendError = ERROR_SUCCESS;
        HWND owner = nullptr;
        HWND lastOther = nullptr;
        RECT baseline{};
        CursorGuard::Sample previous{};
        ULONGLONG armedAt = 0;
        bool tracked = false, havePoint = false;
        static bool ReadCursor(CursorGuard::Sample& sample)
        {
            LASTINPUTINFO input{sizeof(input)};
            if (!GetLastInputInfo(&input) || !GetCursorPos(&sample.point)) return false;
            sample.inputTime = input.dwTime;
            sample.time = GetTickCount64();
            return true;
        }
        static bool MouseBusy()
        {
            return (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) |
                    GetAsyncKeyState(VK_MBUTTON) | GetAsyncKeyState(VK_XBUTTON1) |
                    GetAsyncKeyState(VK_XBUTTON2)) & 0x8000;
        }
};


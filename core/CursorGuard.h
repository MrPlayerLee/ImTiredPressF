#pragma once
#include <windows.h>

// A clip has no public owner. Only recognize the game's exact bounds or
// its center lock, never a smaller arbitrary rectangle belonging to an app.
namespace CursorGuard
{
    inline POINT Center(const RECT& area)
    {
        return {area.left + (area.right - area.left) / 2,
                area.top + (area.bottom - area.top) / 2};
    }
    inline bool GameClip(const RECT& clip, const RECT& client, const RECT& window)
    {
        const auto center = Center(client);
        return EqualRect(&clip, &client) || EqualRect(&clip, &window) ||
            (clip.left == center.x && clip.top == center.y &&
             clip.right == center.x + 1 && clip.bottom == center.y + 1);
    }

    struct Sample
    {
        POINT point{};
        DWORD inputTime{};
        ULONGLONG time{};
    };

    struct DesktopPointer
    {
        static bool GetClip(RECT* clip) { return GetClipCursor(clip) != FALSE; }
        static bool RestoreClip(const RECT* area) { return ClipCursor(area) != FALSE; }
        static bool Move(LONG x, LONG y) { return SetCursorPos(x, y) != FALSE; }
        static bool ReadCursor(Sample& sample)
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

    inline bool ForcedMove(const Sample& before, const Sample& after,
                           const RECT& client, const RECT& window, const RECT* clip)
    {
        if (after.time - before.time > 100 || before.inputTime != after.inputTime ||
            !PtInRect(&window, after.point)) return false;
        const auto center = Center(client);
        if (after.point.x == center.x && after.point.y == center.y)
        {
            // Require a clear jump when another program covers the game.
            return !PtInRect(&window, before.point) ||
                before.point.x < center.x - 32 || before.point.x > center.x + 32 ||
                before.point.y < center.y - 32 || before.point.y > center.y + 32;
        }
        if (PtInRect(&window, before.point)) return false;
        if (!clip || !GameClip(*clip, client, window)) return false;
        const auto clamp = [](LONG value, LONG lo, LONG hi) {
            return value < lo ? lo : (value >= hi ? hi - 1 : value);
        };
        return after.point.x == clamp(before.point.x, clip->left, clip->right) &&
               after.point.y == clamp(before.point.y, clip->top, clip->bottom);
    }
}

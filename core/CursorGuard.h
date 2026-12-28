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

    inline bool RecentInput(const Sample& sample)
    {
        // LASTINPUTINFO uses a 32-bit tick count, including at rollover.
        return static_cast<DWORD>(sample.time) - sample.inputTime < 64;
    }

    inline bool ForcedMove(const Sample& before, const Sample& after,
                           const RECT& client, const RECT& window, const RECT* clip)
    {
        if (after.time - before.time > 100 || before.inputTime != after.inputTime ||
            PtInRect(&window, before.point) || !PtInRect(&window, after.point)) return false;
        if (const auto center = Center(client);
            after.point.x == center.x && after.point.y == center.y) return true;
        if (!clip || !GameClip(*clip, client, window)) return false;
        const auto clamp = [](LONG value, LONG lo, LONG hi) {
            return value < lo ? lo : (value >= hi ? hi - 1 : value);
        };
        return after.point.x == clamp(before.point.x, clip->left, clip->right) &&
               after.point.y == clamp(before.point.y, clip->top, clip->bottom);
    }
}

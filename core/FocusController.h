#pragma once
#include <windows.h>

// This interface intentionally cannot change foreground windows or inject
// system keyboard input. Every input notification names the game HWND.
struct FocusPlatform
{
    virtual ~FocusPlatform() = default;
    virtual HWND Foreground() = 0;
    virtual bool Valid(HWND) = 0;
    virtual bool PrepareBackground(HWND, bool periodic) = 0;
    virtual bool Notify(HWND, bool active) = 0;
    virtual bool Restore(HWND w) { return Notify(w, Foreground() == w); }
    virtual bool SuspendForReturn(HWND) = 0;
    virtual bool Key(HWND, bool down) = 0;
    virtual void Track(HWND) = 0;
    virtual void Guard(HWND) = 0;
    virtual void Untrack() = 0;
    virtual ULONGLONG Now() { return GetTickCount64(); }
};

class FocusController
{
public:
    enum class Phase { Idle, Ready, KeyDown, Stopping, Settling, AwaitingReturn, Recovering };
    explicit FocusController(FocusPlatform& p) : os(p) {}
    bool Busy() const { return phase != Phase::Idle && phase != Phase::AwaitingReturn; }
    bool CanPulse() const { return phase == Phase::Idle ||
        ((phase == Phase::Ready || phase == Phase::AwaitingReturn) &&
         (!needsReturnRepair || os.Foreground() != game)); }
    Phase State() const { return phase; }

    bool Begin(HWND target, bool unchanged)
    {
        if (!CanPulse()) return false;
        if (phase == Phase::AwaitingReturn)
        {
            // A new dialogue can start before the user returns. Keep the
            // pending repair for this same window, even for a plain F.
            if (target != game || !os.Valid(game)) Reset();
            else
            {
                returnObserved = false;
                previousBackground = nullptr;
                phase = Phase::Ready;
            }
        }
        if (!os.Valid(target)) return false;
        if (phase == Phase::Idle)
        {
            game = target;
            os.Track(game);
            phase = Phase::Ready;
        }
        if (target != game) { Stop(); return false; }
        // Only a new, positive OCR sample can call Begin. Motion in the
        // subtitle band cannot tell us whether the game consumed a key.
        const HWND foreground = os.Foreground();
        const bool background = foreground && foreground != game;
        const auto now = os.Now();
        const bool stalled = unchanged && previousBackground == foreground;
        const bool periodic = previousBackground && now - plainSince >= 1000;
        if (background && previousBackground && (stalled || periodic) &&
            os.PrepareBackground(game, !stalled) && os.Foreground() == foreground)
        {
            // Even a timed-out activation may have reached the game.
            needsReturnRepair = pendingRestore = true;
            if (!os.Notify(game, true)) { Stop(); return false; }
            os.Guard(game);
        }
        // Require a plain pulse between assisted attempts. Switching between
        // other apps must not keep postponing the deadline indefinitely.
        if (background && !pendingRestore && !previousBackground) plainSince = now;
        previousBackground = background && !pendingRestore ? foreground : nullptr;
        held = true; // Timeout may mean key-down was processed: always pair it.
        if (!os.Key(game, true)) { Stop(); return false; }
        keyDownAt = os.Now();
        phase = Phase::KeyDown;
        if (needsReturnRepair) os.Guard(game);
        return true;
    }

    void Tick(bool allowInput)
    {
        if (phase == Phase::Idle) return;
        if (!os.Valid(game)) { Reset(); return; }
        // A real return can precede the end of dialogue or the end of the
        // delayed-clip watch. Do not drop the repair at either boundary.
        if (needsReturnRepair && (phase == Phase::Ready || phase == Phase::Settling) &&
            os.Foreground() == game)
        {
            phase = Phase::AwaitingReturn;
            returnObserved = false;
        }
        if (phase == Phase::AwaitingReturn)
        {
            // No timeout: the user may return minutes after input stopped.
            // Do not send messages or alter cursor clipping in another app.
            if (os.Foreground() != game) { returnObserved = false; return; }
            if (!returnObserved) { returnObserved = true; returnAt = os.Now(); return; }
            if (os.Now() - returnAt < 100) return;
            // Give the engine a real frame boundary between input-device release
            // and reacquisition, with the game already genuinely foreground.
            phase = Phase::Recovering;
            returnAt = os.Now();
            suspended = os.SuspendForReturn(game);
            return;
        }
        if (phase == Phase::Recovering)
        {
            if (os.Now() - returnAt < 100) return;
            if (!os.Restore(game)) return;
            if (suspended && os.Foreground() == game) Reset();
            else { phase = Phase::AwaitingReturn; returnObserved = false; }
            return;
        }
        if (os.Foreground() == game) previousBackground = nullptr;
        if (!allowInput && phase != Phase::Settling) Stop();
        else if (phase == Phase::KeyDown && os.Now() - keyDownAt >= 30)
        {
            phase = Release() ? Phase::Ready : Phase::Stopping;
        }
        else if (phase == Phase::Stopping) Stop();
        else if (phase == Phase::Settling)
        {
            // The last key-up already restored focus. Only watch for a late
            // cursor lock here, without replaying activation on Alt+Tab.
            os.Guard(game);
            if (os.Now() - settleStarted >= 1000)
            { phase = Phase::AwaitingReturn; returnObserved = false; }
            return;
        }
        if (Busy() && needsReturnRepair) os.Guard(game);
    }

    void Stop()
    {
        if (!Busy() || phase == Phase::Settling || phase == Phase::Recovering) return;
        phase = Phase::Stopping;
        if (!os.Valid(game)) { Reset(); return; }
        if (!Release()) { if (needsReturnRepair) os.Guard(game); return; }
        if (!needsReturnRepair) { Reset(); return; }
        os.Guard(game);
        // Time-based cleanup is stable even when UI timers are delayed.
        settleStarted = os.Now();
        phase = Phase::Settling;
    }

private:
    bool Release()
    {
        if (held && !os.Key(game, false)) return false;
        held = false;
        if (pendingRestore && !os.Restore(game)) return false;
        pendingRestore = false;
        return true;
    }

    void Reset()
    {
        os.Untrack(); game = nullptr; held = false; phase = Phase::Idle;
        previousBackground = nullptr; pendingRestore = false;
        needsReturnRepair = false; returnObserved = false; suspended = false;
    }
    FocusPlatform& os;
    HWND game = nullptr;
    Phase phase = Phase::Idle;
    bool held = false;
    bool pendingRestore = false;
    HWND previousBackground = nullptr;
    ULONGLONG plainSince = 0;
    ULONGLONG keyDownAt = 0;
    ULONGLONG settleStarted = 0, returnAt = 0;
    bool needsReturnRepair = false, returnObserved = false, suspended = false;
};

#pragma once
#include <stdint.h>

// Only the main loop touches tone(). A newer command supersedes any queued
// notes. A slow network callback never replays old feedback after a reconnect.
struct LampCue {
    enum class Kind : uint8_t { Idle, Startup, On, Off, Beep };
    Kind kind = Kind::Idle;
    uint8_t step = 0, count = 0;
    uint32_t due = 0;
    bool stop = false;

    void queue(Kind next, uint32_t now, uint8_t beeps = 1) {
        kind = next;
        step = 0;
        count = next == Kind::Beep ? (beeps > 10 ? 10 : beeps) : 3;
        due = now;
        stop = true;
    }

    template<class Output>
    void service(uint32_t now, bool enabled, Output output) {
        if (!enabled) {
            if (kind != Kind::Idle || stop) output(0, 0);
            kind = Kind::Idle;
            stop = false;
            return;
        }
        if (kind == Kind::Idle || int32_t(now - due) < 0) return;
        if (stop) { output(0, 0); stop = false; }
        if (step >= count) { kind = Kind::Idle; return; }
        static const uint16_t notes[][3] = {{262,294,330}, {330,349,392}, {392,349,330}};
        const bool beep = kind == Kind::Beep;
        output(beep ? 1200 : notes[uint8_t(kind)-1][step], beep ? 60 : 90);
        ++step;
        due = now + (beep ? 90 : 100);
    }
};

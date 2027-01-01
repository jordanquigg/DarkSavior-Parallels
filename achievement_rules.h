#pragma once
#include "achievement_hooks.h"

namespace achievements {
// IDs in recomplauncher.json are permanent. Keep the last sample and challenge
// state on the host, separate from both Saturn saves and rewindable snapshots.
constexpr unsigned award(unsigned id) { return 1u << (id - 1); }

struct Sample {
    bool valid{}, committed{}, bilanWon{}, dunbarWon{}, rescued{}, poolFight{};
    bool grounded{}, walking{}, inDialogue{};
    uint8_t route{}, mode{}, phase{}, roster{}, newest{}, bottles{}, keys{};
    uint16_t room{}, transition{}, hp{}, maxHp{};
    int16_t x{}, y{}, z{};
    uint32_t opponent{}, result{};

    bool story() const { return route == 0x80 || route == 0x40 || route == 0x20 || route == 0x10; }
    bool battle() const { return mode == 8 && phase != 0; }
    bool port() const { return room == 292 || room == 392 || room == 580; }
    bool headquarters() const {
        return room == 301 || (room >= 304 && room <= 306) ||
               (room >= 415 && room <= 418) || room == 642;
    }
};

struct Tracker {
    Sample prev{};
    bool enteringHQ{}, rescuing{}, clean{};

    void reset(Sample now = {}) {
        prev = now;
        enteringHQ = rescuing = clean = false;
    }

    unsigned update(const Sample& s, const Signals& events) {
        const auto p = prev;
        if (!s.valid || !p.valid || events.fileLoading || events.fileLoaded) {
            reset(events.fileLoading ? Sample{} : s);
            return 0;
        }
        prev = s;
        unsigned hits = 0;
        // Only the game's result writer counts. The cumulative clear flags
        // also appear when loading an old file and while browsing Continue.
        for (unsigned i = 0; i < 5; ++i)
            if (events.clear == (0x80u >> i)) hits |= award(11 + i);

        const bool sameRoom = s.room == p.room;
        if (s.committed && ((s.route == 0x80 && s.room == 39 && !p.bilanWon && s.bilanWon) ||
                            ((s.route == 0x40 || s.route == 0x20) && !p.committed) ||
                            (s.route == 0x08 && p.route == 0x80 && p.room == 39)))
            hits |= award(1);
        if (events.bottle && !s.committed && s.bottles &&
            (s.room == 21 || s.room == 368 || s.room == 556))
            hits |= award(2);
        if (sameRoom && s.port() && !s.transition && !p.transition && !s.mode && !s.phase &&
            s.grounded && s.y == 80 && s.walking && (s.x != p.x || s.z != p.z))
            hits |= award(3);

        if (s.story() && s.battle() && p.battle() && p.opponent == s.opponent &&
            s.opponent && s.result == 0x80 && s.roster == p.roster + 1 &&
            s.roster <= 12 && s.newest == s.opponent) {
            hits |= award(4);
            if (s.opponent == 4) hits |= award(7);
        }
        if (events.key && s.keys && s.dunbarWon && (s.room == 0 || s.room == 356))
            hits |= award(5);
        if (events.trade) hits |= award(6);

        if (!s.headquarters()) enteringHQ = false;
        else if (!p.headquarters()) enteringHQ = true;
        if (enteringHQ && !s.transition && !s.mode) {
            hits |= award(8);
            enteringHQ = false;
        }
        // Flag 0x86 is set when Drizzit wakes, well before the rescue
        // conversation returns control. Entering the chamber alone sets 0x85.
        if (s.route != 0x80 || s.room != 88 || !s.rescued) rescuing = false;
        else if (!p.rescued && sameRoom && s.inDialogue) rescuing = true;
        if (rescuing && !s.inDialogue) {
            hits |= award(9);
            rescuing = false;
        }
        if (sameRoom && (s.room == 544 || s.room == 162 || s.room == 327 || s.room == 521) &&
            s.poolFight && p.opponent == 37 && p.battle() && p.phase == 8 && !s.phase && !s.mode)
            hits |= award(10);

        // 5 -> 1 is another round, not a new fight. A restored or interrupted
        // fight has no continuous health history and cannot earn this bonus.
        if (!s.story() || !s.battle()) clean = false;
        else if (!p.phase && s.phase == 1)
            clean = s.opponent && s.hp && s.hp == s.maxHp;
        else if (!p.battle() || p.opponent != s.opponent || p.route != s.route ||
                 s.hp < p.hp || s.phase == 9)
            clean = false;
        if (clean && s.phase == 8 && p.phase != 8) {
            hits |= award(16);
            clean = false;
        }
        return hits;
    }
};
}

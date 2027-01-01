#include "achievement_rules.h"
#include "achievements.h"
#include "sh2.h"
#include <cassert>
#include <cstdlib>
#include <cwchar>
#include <initializer_list>

// Synthetic fields only. This program must never start a launcher session.
uint8_t g_wram_h[1 << 20]{}, g_wram_l[1 << 20]{};
uint32_t g_sh2_watch_lo{}, g_sh2_watch_len{};
void sh2_watch_store(uint32_t, uint32_t, int) { std::abort(); }
uint32_t sh2_io_read(uint32_t, int) { std::abort(); }
void sh2_io_write(uint32_t, uint32_t, int) { std::abort(); }

using namespace achievements;

static void boundaries() {
    Sample s{};
    s.valid = true;
    s.route = 0x80;
    s.room = 21;
    Tracker t;
    t.reset(s);
    s.bottles = 1;
    assert(!t.update(s, {})); // inventory alone
    s.committed = true;
    assert(!t.update(s, {.bottle=true})); // cabin on retry path
    s.room = 39;
    assert(!t.update(s, {}));
    s.bilanWon = true;
    assert(t.update(s, {}) == award(1));
    assert(!t.update(s, {}));
    for (auto branch : {0x40, 0x20}) {
        s.committed = false;
        s.route = branch;
        t.reset(s);
        s.committed = true;
        assert(t.update(s, {}) == award(1));
    }
    s.room = 292;
    s.walking = true;
    s.y = 80;
    assert(!t.update(s, {}));
    s.x++;
    assert(!t.update(s, {})); // airborne
    s.grounded = true;
    assert(!t.update(s, {})); // stationary
    s.room = 301;
    s.transition = 1;
    assert(!t.update(s, {}));
    t.reset(s);
    s.transition = 0;
    assert(!t.update(s, {})); // restored inside
    s.room = 356;
    s.keys = 1;
    assert(!t.update(s, {.key=true}));
    s.rescued = true;
    assert(!t.update(s, {})); // wrong route
    s.room = 544;
    s.poolFight = true;
    s.mode = 8;
    s.phase = 9;
    s.opponent = 37;
    assert(!t.update(s, {}));
    s.mode = s.phase = 0;
    assert(!t.update(s, {})); // death
    assert(!t.update(s, {.clear=0xc0}));
    assert(!t.update(s, {.fileLoading=true,.trade=true}));
    assert(!t.update(s, {.fileLoaded=true,.trade=true}));
    s.valid = false;
    assert(!t.update(s, {.trade=true,.clear=0x80}));
    s.valid = true;
    assert(!t.update(s, {.trade=true}));
}

static void battles() {
    for (int trial = 0; trial < 6; ++trial) {
        Tracker t;
        Sample s{};
        s.valid = true;
        s.route = trial == 4 ? 8 : 0x80;
        s.opponent = 4;
        s.roster = 1;
        s.hp = s.maxHp = 80;
        t.reset(s);
        s.mode = 8;
        s.phase = 1;
        assert(!t.update(s, {}));
        if (trial == 1) s.hp--;
        if (trial == 2) t.reset(s);
        if (trial == 3) s.opponent = 3;
        s.phase = 5;
        assert(!t.update(s, {}));
        s.hp = 80;
        s.phase = 1;
        assert(!t.update(s, {}));
        s.phase = 41;
        s.result = 128;
        assert(!t.update(s, {})); // no roster change
        s.phase = 8;
        s.newest = trial == 5 ? 3 : 4;
        s.roster++;
        unsigned want = trial < 3 ? award(4) | award(7) : 0;
        if (trial == 0 || trial == 5) want |= award(16);
        assert(t.update(s, {}) == want);
        assert(!t.update(s, {}));
    }
}

int main() {
    if (std::getenv("RL_SESSION") || !std::getenv("RL_ACH_TEST")) return 2;
    boundaries();
    battles();
    Session offline(false);
    st32(0x0600f484, 0xd1766112);
    st32(0x002920d8, 0x002a0cb4);
    st8(0x060fe77c, 0x80);
    st8(0x060fdcfd, 6);
    field();
    pending.clear = 0x80;
    field();
    assert(!next_notice());
    st8(0x060fdcfd, 0);
    st16(0x060fdd3e, 21);
    restored();
    st8(0x002fb0df, 1);
    pending.bottle = true;
    field();
    assert(std::wcscmp(next_notice(), L"Message in a Bottle") == 0);
    restored();
    pending.bottle = true;
    field();
    assert(!next_notice()); // same session
    st16(0x060fdd3e, 39);
    st8(0x060fdc90, 0x20);
    st8(0x060fdc6f, 0x80);
    field();
    st16(0x060fdd3e, 292);
    st16(0x060def02, 80);
    field();
    st8(0x060def83, 1);
    st16(0x060def00, 1);
    field();
    st32(0x002fb008, 4);
    st8(0x002fb0c3, 1);
    st8(0x060fdcef, 8);
    st8(0x060fdcf2, 1);
    st16(0x060defb4, 80);
    st16(0x060defb6, 80);
    field();
    st8(0x060fdcf2, 8);
    st32(0x002fb010, 128);
    st8(0x002fb0c3, 2);
    st8(0x002fb0c6, 4);
    field();
    st8(0x060fdcef, 0);
    st8(0x060fdcf2, 0);
    st16(0x060fdd3e, 356);
    st8(0x060fdc78, 1);
    st8(0x002fb0e2, 1);
    pending.key = true;
    field();
    pending.trade = true;
    field();
    st16(0x060fdd3e, 301);
    field();
    st16(0x060fdd3e, 88);
    st8(0x060fdc57, 1);
    field();
    st8(0x060fdc7c, 0x40);
    field();
    st8(0x060fdc57, 0);
    field();
    st16(0x060fdd3e, 544);
    st8(0x060fdc88, 0x40);
    st32(0x002fb008, 37);
    st8(0x060fdcef, 8);
    st8(0x060fdcf2, 8);
    field();
    st8(0x060fdcef, 0);
    st8(0x060fdcf2, 0);
    field();
    for (unsigned i = 0; i < 5; ++i) {
        pending.clear = 0x80 >> i;
        field();
    }
    int left = 0;
    while (next_notice()) ++left;
    assert(left == 15);
    return 0;
}

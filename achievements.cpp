#include "achievements.h"
#include "achievement_rules.h"
#include "rl_achievements.h"
#include "sh2.h"
#include <cstdlib>
#include <cstring>

namespace achievements {
namespace {
struct Entry { const char* event; const wchar_t* title; };
constexpr Entry list[] = {
#include "achievement_list.inc"
};
constexpr unsigned count = sizeof list / sizeof *list;
static_assert(count == 16);
Tracker tracker;
bool active, testing, casual;
unsigned emitted, notices;

bool enabled(const char* name) {
    const char* value = std::getenv(name);
    return value && *value && std::strcmp(value, "0");
}

// US gameplay overlays only. These addresses are reused by the intro, title
// and debug screens. Attract mode runs an actual fight using the same code.
Sample sample() {
    Sample s{};
    s.valid = ld32(0x0600f484) == 0xd1766112 && ld32(0x002920d8) == 0x002a0cb4 &&
              !ld8(0x060fdcfd);
    if (!s.valid) return s;
    s.route = ld8(0x060fe77c);
    s.room = ld16(0x060fdd3e);
    s.transition = ld16(0x060fdd44);
    s.mode = ld8(0x060fdcef);
    s.phase = ld8(0x060fdcf2);
    s.committed = ld8(0x060fdc90) & 0x20;
    s.bilanWon = ld8(0x060fdc6f) & 0x80;
    s.dunbarWon = ld8(0x060fdc78) & 1;
    s.rescued = ld8(0x060fdc7c) & 0x40;
    s.inDialogue = ld8(0x060fdc57) != 0;
    s.poolFight = ld8(0x060fdc88) & 0x40;
    s.bottles = ld8(0x002fb0df);
    s.keys = ld8(0x002fb0e2);
    s.opponent = ld32(0x002fb008);
    s.result = ld32(0x002fb010);
    s.roster = ld8(0x002fb0c3);
    if (s.roster && s.roster <= 12) s.newest = ld8(0x002fb0c4 + 2 * (s.roster - 1));
    constexpr unsigned player = 0x060def00;
    s.x = int16_t(ld16(player));
    s.y = int16_t(ld16(player + 2));
    s.z = int16_t(ld16(player + 4));
    s.grounded = !ld16(player + 0x5a) && !ld16(player + 0x5c) && !(ld8(player + 0x81) & 0x81);
    const auto gait = ld8(player + 0x83);
    s.walking = gait == 1 || gait == 2;
    s.hp = ld16(player + 0xb4);
    s.maxHp = ld16(player + 0xb6);
    return s;
}
}

Session::Session(bool interactive) {
    pending = {};
    tracker.reset();
    emitted = notices = 0;
    casual = false;
    const char* session = std::getenv("RL_SESSION");
    const bool live = session && *session;
    testing = enabled("RL_ACH_TEST") && !live;
    active = testing || (interactive && live && !enabled("RL_ACH_TEST"));
    if (!active) return;
    rl_ach_set_info("darksavior-parallels", "0.1.0-preview.17");
    // A zero return also covers offline tests and a launcher that is starting.
    rl_ach_init("", nullptr, nullptr);
}

Session::~Session() {
    if (active) rl_ach_shutdown();
    active = testing = false;
}

bool load_changes_mode() { return active && !testing && !casual; }

void restored() {
    pending = {};
    if (!active) return;
    tracker.reset(sample());
    notices = 0;
    casual = true;
    rl_ach_casual("save_state");
    rl_ach_save_loaded();
}

void field() {
    if (!active) return;
    rl_ach_frame();
    const auto events = pending;
    pending = {};
    pending.fileLoading = events.fileLoading;
    if (events.fileLoaded) rl_ach_save_loaded();
    const auto fresh = tracker.update(sample(), events) & ~emitted;
    if (!fresh) return;
    emitted |= fresh;
    for (unsigned i = 0; i < count; ++i)
        if (fresh & award(i + 1)) rl_ach_event(list[i].event);
    if (testing) notices |= fresh;
}

const wchar_t* next_notice() {
    // Live notifications and account history belong to RecompLauncher.
    if (notices) for (unsigned i = 0; i < count; ++i) {
        if (!(notices & award(i + 1))) continue;
        notices &= ~award(i + 1);
        return list[i].title;
    }
    return nullptr;
}
}

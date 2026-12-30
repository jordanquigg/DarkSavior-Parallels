#include "actions.h"
#include "snapshot.h"
#include "p_p002_funcs.h"

namespace actions {
namespace {
constexpr uint32_t player=0x060DEF00, input=0x060FE1AC;
constexpr uint16_t satA=0x0400,satB=0x0100,satY=0x0020;
enum Choice : uint8_t { Idle, Jump, Interact, Swing };
// Mirror the two controller copies in PROGRAM.002. Only the player's
// accepted input matters, even if a new poll occurs before the field update.
uint8_t sampled, captured, latched, choice;

// Modern Attack and Original Saturn Y both arrive as Y. Original A stays
// available for its normal combined Talk / confirm / field action.
constexpr uint32_t text=0x002D0000, writer=text+0x20C;
constexpr uint8_t sources=0x0E, stops=0xF0; // delay, wait, page or choice
enum Press : uint8_t { Up, Gameplay, Dialogue };
Press press;
bool pendingReveal;

bool writing(uint8_t flags) {
    return (flags&sources) && !(flags&stops);
}

uint16_t dialogue_input(uint16_t buttons) {
    const bool down=buttons&satY;
    if (down || pendingReveal) {
        // Only the resident P004 text writer owns the button. A battle
        // can leave the old writer address in memory with no active text.
        const uint8_t flags=ld32(0x00293D1C)==0x38A38916 && ld32(text+0x124)==writer
                            ? ld8(text) : 0;
        // The writer runs less frequently than the controller poll. Keep
        // a short tap until the writer sees it, never past a page boundary.
        if (!writing(flags)) pendingReveal=false;
        else if (down && press==Up) pendingReveal=true;
        if (down && (flags&(sources|stops))) press=Dialogue;
    }
    if (!down) press=Up;
    else if (press==Up) press=Gameplay;
    // Swallow the entire press before combat can translate it into A.
    // Talk, directions and every other simultaneous input still pass.
    return press==Dialogue ? buttons&~(satY|slash) : buttons;
}

// The original, read-only actor query checks facing, contact volumes, height
// and actor flags. Its only loop walks 256-byte actors up to the terminator.
// Bound it before using a scratch CPU so it can never advance guest time.
bool target(uint32_t table,uint32_t mask) {
    SH2Context query{};
    query.gbr=player;
    query.r[1]=table;
    query.r[6]=mask;
    query.budget=1024;
    p_p002::f_06010224(query);
    return query.t;
}

bool conversation_or_terrain() {
    unsigned facing=ld8(player+38);
    if (facing>3) return false;
    unsigned n=1;
    while (n<256 && !(ld8(player+256*n+8)&128)) ++n;
    if (n==256) return false;

    // FF54 extends Garian's reach across up to four counter tiles.
    constexpr int step[]={-128,1,128,-1};
    uint32_t tile=0x002EF004+ld16(player+192);
    if (facing==1 || facing==2) tile+=step[facing];
    uint32_t table=0x0601040C;
    while (table<0x0601044C && ld8(tile+=step[facing])==16) table+=16;
    if (target(table,0x80)) return true;

    // Doors and special terrain use the second interaction handler.
    switch (facing) {
        case 0: if (ld8(0x060FDC62)==9) return true; break;
        case 1: if (ld8(0x060FDC65)==15 || ld8(0x060FDC66)==15) return true; break;
        case 2: if (ld8(0x060FDC65)==14 || ld8(0x060FDC68)==14) return true; break;
        case 3: if (ld8(0x060FDC64)==10) return true; break;
    }
    return false;
}
} // namespace

uint16_t sample(uint16_t buttons) {
    buttons=dialogue_input(buttons);
    sampled=uint8_t(buttons&tags);
    // During a fight P005 consumes the pad separately. Route it before
    // P002 adds the button mask to its running accumulator at 0600C858.
    // Check the field routine is resident before reading its battle flag.
    if (sampled && ld32(0x0600F484)==0xD1766112 && ld8(0x060FDCF2)) {
        if (sampled&jumpTalk) buttons=(buttons&~satA)|satB;
        if (sampled&slash) buttons=(buttons&~satY)|satA;
        sampled=0;
    }
    return buttons & ~tags;
}
void capture(uint32_t buttons) {
    captured=sampled;
    if (!(buttons&satA)) captured&=~jumpTalk;
    if (!(buttons&satY)) captured&=~slash;
}
void latch() {
    latched=captured;
    if (!(latched&jumpTalk) || choice==Swing) choice=Idle;
}
void field() {
    if (!latched) return;
    auto pad=ld32(input);
    if ((latched&slash) && (pad&satY)) {
        choice=Swing;
        st32(input,(pad&~satY)|satA);
    } else if ((latched&jumpTalk) && (pad&satA)) {
        // A single held press must not change from a jump into an interaction
        // when moving past an actor. In battle the interaction path is off.
        if (choice==Idle)
            choice=(!ld8(0x060FDCF2) && conversation_or_terrain()) ? Interact : Jump;
        if (choice==Jump) st32(input,(pad&~satA)|satB);
    }
}
bool attack_pickup() { return choice==Swing && !ld8(0x060FDCF2); }
bool interact_only() { return choice==Interact; }
bool take_reveal() {
    const bool requested=pendingReveal;
    pendingReveal=false;
    return requested && writing(ld8(text));
}
bool soft_wrap() {
    // A page break also sets the newline bit, but sets a wait flag too.
    return writing(ld8(text)) && (ld8(writer+76)&0x80);
}
void reset() {
    sampled=captured=latched=choice=0;
    press=Up;
    pendingReveal=false;
}
void state(snapshot::Archive& a) {
    // The original four-byte record used only two bits of the sample.
    // Old saves have the new press state clear. Never pass it to capture().
    uint8_t packed=uint8_t(sampled | (press<<2) | (pendingReveal<<4));
    a(packed,captured,latched,choice);
    snapshot::require(packed<32 && ((packed>>2)&3)<=Dialogue &&
                      captured<=tags && latched<=tags && choice<=Swing);
    if (a.reading) {
        sampled=packed&tags;
        press=Press((packed>>2)&3);
        pendingReveal=packed&16;
    }
}
} // namespace actions

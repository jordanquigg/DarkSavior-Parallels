#pragma once
#include "sh2.h"

// The generated code still makes normal native calls. Only the small guest
// continuation (module, entry, instruction, latched branch target) survives a
// save. The linked list itself is local to the live C++ stack.
namespace resume {
struct Site { uint32_t module, entry, pc, target; };
struct Active;
inline Active* top[2]{};
inline const Site* next[2]{};
inline bool pending(const SH2Context& c) { return next[c.cpu] != nullptr; }
struct Active {
    Active*& head;
    Active* parent;
    Site site;
    Active(const SH2Context& c, Site s) : head(top[c.cpu]), parent(head), site(s) { head=this; }
    ~Active() { head=parent; }
    Active(const Active&)=delete;
};
[[noreturn]] void invalid();
Site take(SH2Context&,uint32_t module,uint32_t entry);
void enter(SH2Context&);
void finish_poll(SH2Context&);
uint32_t finish_wait(SH2Context&);

// An interrupt can interrupt the poll immediately before a call. In that
// case finish the interrupt first, then make the call for the first time.
inline void before_call(SH2Context& c, bool& joining) {
    if (SH2_UNLIKELY(joining)) {
        joining=false;
        const Site* p=next[c.cpu];
        if (!p || (!p->module && !p->entry)) finish_poll(c);
    } else SH2_POLL(c);
}
inline void point(SH2Context& c, Site s, bool& joining) {
    if (SH2_UNLIKELY(joining)) {
        joining=false;
        Active here(c,s);
        finish_poll(c);
    } else if (SH2_UNLIKELY(--c.budget<0)) {
        Active here(c,s);
        sh2_poll(c);
    }
}
} // namespace resume

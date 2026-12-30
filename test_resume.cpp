// The synthetic CPU and expander tests link no devices and cannot load a state.
#include "resume.h"
#include <cstdlib>
namespace resume {
[[noreturn]] void invalid() { std::abort(); }
Site take(SH2Context&,uint32_t,uint32_t) { invalid(); }
void enter(SH2Context&) { invalid(); }
void finish_poll(SH2Context&) { invalid(); }
uint32_t finish_wait(SH2Context&) { invalid(); }
}

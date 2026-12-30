/* Keep native callback addresses and cycle tables out of the state file. */
#include <stddef.h>
#include "m68kcpu.h"

void *ds_m68k_data(void) { return &m68ki_cpu; }
size_t ds_m68k_size(void) { return offsetof(m68ki_cpu_core,cyc_instruction); }

#pragma once

#include <stdint.h>
#include <ucs/types.h>

struct cpu_info {
    char vendor[13];
    char brand[49];
    uint32_t max_basic_leaf;
    uint32_t max_ext_leaf;
    uint32_t features_ecx;
    uint32_t features_edx;
    uint32_t ext_features_edx;
};

void cpu_init(void);
const struct cpu_info *cpu_get_info(void);

void cpu_idle(void);              /* halt until the next interrupt */
void cpu_irq_disable(void);
void cpu_reboot(void) NORETURN;
void cpu_halt_forever(void) NORETURN;
void cpu_poweroff(void) NORETURN;
void cpu_debug_exit(uint32_t code);

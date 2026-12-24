#pragma once

#include <stdint.h>

/* Architecture/platform timer interface. On x86_64/PC this is backed by the
 * 8253/8254 PIT, but the generic kernel only depends on these calls. */

void timer_init(uint32_t hz);
void timer_on_irq(void);
uint64_t timer_ticks(void);
uint32_t timer_hz(void);
uint64_t timer_uptime_ms(void);
void timer_sleep_ms(uint32_t ms);   /* requires interrupts enabled */

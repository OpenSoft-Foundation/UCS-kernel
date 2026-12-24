#pragma once

#include <stdint.h>

#define PIC_IRQ_TIMER    0
#define PIC_IRQ_KEYBOARD 1

void pic_init(void);
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_send_eoi(uint8_t irq);

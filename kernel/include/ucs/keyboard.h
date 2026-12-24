#pragma once

void keyboard_init(void);
void keyboard_on_irq(void);
int keyboard_getc(void);   /* -1 if empty */

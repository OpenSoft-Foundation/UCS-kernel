#include <ucs/timer.h>
#include <ucs/io.h>
#include <ucs/jobs.h>

/* x86 PC programmable interval timer (8253/8254), channel 0. */
#define PIT_CHANNEL0 0x40
#define PIT_COMMAND  0x43
#define PIT_BASE_HZ  1193182u

static volatile uint64_t timer_tick_count;
static uint32_t timer_frequency = 100;

void timer_init(uint32_t hz)
{
    if (hz == 0)
        hz = 100;
    if (hz > 1000)
        hz = 1000;
    timer_frequency = hz;
    timer_tick_count = 0;

    uint32_t divisor = PIT_BASE_HZ / hz;
    if (divisor < 1)
        divisor = 1;
    if (divisor > 65535)
        divisor = 65535;

    outb(PIT_COMMAND, 0x36);   /* channel 0, lobyte/hibyte, mode 3 */
    outb(PIT_CHANNEL0, (uint8_t)(divisor & 0xFF));
    outb(PIT_CHANNEL0, (uint8_t)((divisor >> 8) & 0xFF));
}

void timer_on_irq(void)
{
    timer_tick_count++;
    job_queue_tick(&job_queue, timer_tick_count);
}

uint64_t timer_ticks(void)
{
    return timer_tick_count;
}

uint32_t timer_hz(void)
{
    return timer_frequency;
}

uint64_t timer_uptime_ms(void)
{
    return timer_tick_count * 1000ULL / timer_frequency;
}

void timer_sleep_ms(uint32_t ms)
{
    if (ms == 0)
        return;
    uint64_t need = ((uint64_t)ms * timer_frequency + 999ULL) / 1000ULL;
    if (need == 0)
        need = 1;
    uint64_t target = timer_tick_count + need;
    while ((int64_t)(timer_tick_count - target) < 0)
        hlt();
}

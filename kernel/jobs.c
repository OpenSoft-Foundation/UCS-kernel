#include <ucs/jobs.h>
#include <ucs/string.h>
#include <ucs/timer.h>
#include <ucs/kprintf.h>

job_queue_t job_queue;

void job_queue_init(job_queue_t *jq) {
    jq->count = 0;
}

void job_queue_add(job_queue_t *jq, void (*fn)(void *), void *data, uint32_t period_ms) {
    if (jq->count >= 16) return;
    job_t *j = &jq->jobs[jq->count];
    j->fn = fn;
    j->data = data;
    j->period_ms = period_ms;
    j->next_run = timer_ticks();  // start now
    j->running = true;
    jq->count++;
}

void job_queue_tick(job_queue_t *jq, uint32_t ticks) {
    for (size_t i = 0; i < jq->count; i++) {
        job_t *j = &jq->jobs[i];
        if (!j->running) continue;
        if (ticks >= j->next_run) {
            j->fn(j->data);
            j->next_run = ticks + j->period_ms;
        }
    }
}

// Job functions
void job_startup(void *data) {
    static bool started = false;
    if (!started) {
        kprintf("systemd: jobs started\n");
        started = true;
    }
}

void job_heartbeat(void *data) {
    (void)data;  // unused
    kprintf("heartbeat: %lu ticks\n", (unsigned long)timer_ticks());
}
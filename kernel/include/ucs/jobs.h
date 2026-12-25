#ifndef JOBS_H
#define JOBS_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct job {
    void (*fn)(void *);
    void *data;
    uint32_t period_ms;
    uint32_t next_run;
    bool running;
} job_t;

typedef struct {
    job_t jobs[16];
    size_t count;
} job_queue_t;

extern job_queue_t job_queue;

void job_queue_init(job_queue_t *jq);
void job_queue_add(job_queue_t *jq, void (*fn)(void *), void *data, uint32_t period_ms);
void job_queue_tick(job_queue_t *jq, uint32_t ticks);

void job_startup(void *data);
void job_heartbeat(void *data);

#endif
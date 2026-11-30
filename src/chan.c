#include "common.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    const edge_handle_t *from;
    const edge_handle_t *to;
    const char          *name;
    unsigned int         seed;
} direction_t;

static double g_p;

__attribute__((format(printf, 1, 2)))
static void chan_log(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    int n = snprintf(buf, sizeof buf, "[CHAN] ");

    va_start(ap, fmt);
    vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", buf);
}

int chan_corrupt(msg_t *m, double p, unsigned int *seed)
{
    int changed = 0;

    for (int i = 0; i < m->len; i++) {
        double u = (double)rand_r(seed) / ((double)RAND_MAX + 1.0);
        if (u < p) {
            int c = (unsigned char)m->data[i];
            int r = 32 + rand_r(seed) % 94;
            if (c >= 32 && c <= 126 && r >= c)
                r++;
            m->data[i] = (char)r;
            changed++;
        }
    }
    return changed;
}

static void *run_direction(void *arg)
{
    direction_t *d = arg;
    msg_t m;

    for (;;) {
        if (slot_recv(d->from, SLOT_DOWN, &m) < 0) {
            chan_log("IPC structures were removed, exiting");
            exit(0);
        }

        switch (m.type) {
        case MSG_DATA: {
            int k = chan_corrupt(&m, g_p, &d->seed);
            chan_log("%s: corrupted %d/%d chars", d->name, k, m.len);
            break;
        }
        case MSG_TERM:
            chan_log("%s: TERM -> forwarding unchanged, exiting", d->name);
            slot_send(d->to, SLOT_UP, &m);
            exit(0);
        case MSG_ACK:
        case MSG_NACK:
        default:
            break;
        }

        if (slot_send(d->to, SLOT_UP, &m) < 0) {
            chan_log("IPC structures were removed, exiting");
            exit(0);
        }
    }
    return NULL;
}

void chan_main(double p, const edge_handle_t edges[NUM_EDGES])
{
    static direction_t dir[2];
    unsigned int base = (unsigned int)time(NULL) ^ ((unsigned int)getpid() << 16);

    g_p = p;

    dir[0].from = &edges[EDGE_ENC1_CHAN];
    dir[0].to   = &edges[EDGE_CHAN_ENC2];
    dir[0].name = "1->2";
    dir[0].seed = base ^ 0x9E3779B9u;

    dir[1].from = &edges[EDGE_CHAN_ENC2];
    dir[1].to   = &edges[EDGE_ENC1_CHAN];
    dir[1].name = "2->1";
    dir[1].seed = base ^ 0x7F4A7C15u;

    pthread_t t;
    int err = pthread_create(&t, NULL, run_direction, &dir[1]);
    if (err != 0) {
        fprintf(stderr, "[CHAN] pthread_create: %s\n", strerror(err));
        exit(1);
    }

    run_direction(&dir[0]);
    exit(0);
}

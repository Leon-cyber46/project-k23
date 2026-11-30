#include "common.h"
#include "hash.h"

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int                  g_side;
static int                  g_max_attempts;
static const edge_handle_t *g_pedge;
static const edge_handle_t *g_cedge;

static sem_t g_reply_sem;
static int   g_last_reply;

__attribute__((format(printf, 1, 2)))
static void enc_log(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    int n = snprintf(buf, sizeof buf, "[ENC%d] ", g_side);

    va_start(ap, fmt);
    vsnprintf(buf + n, sizeof buf - (size_t)n, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", buf);
}

static void ipc_gone(void)
{
    enc_log("IPC structures were removed, exiting");
    exit(0);
}

static void send_to_p(const msg_t *m)
{
    if (slot_send(g_pedge, SLOT_UP, m) < 0)
        ipc_gone();
}

static void send_to_chan(const msg_t *m)
{
    if (slot_send(g_cedge, SLOT_DOWN, m) < 0)
        ipc_gone();
}

static void send_control(int type)
{
    msg_t r;
    memset(&r, 0, sizeof r);
    r.type = type;
    send_to_chan(&r);
}

static void wait_reply(void)
{
    for (;;) {
        if (sem_wait(&g_reply_sem) == 0)
            return;
        if (errno != EINTR) {
            perror("sem_wait");
            exit(1);
        }
    }
}

static void *tx_loop(void *arg)
{
    (void)arg;
    msg_t in, frame, out;
    char csum[CSUM_LEN + 1];

    for (;;) {
        if (slot_recv(g_pedge, SLOT_DOWN, &in) < 0)
            ipc_gone();

        if (in.type == MSG_TERM) {
            enc_log("TERM from P%d -> forwarding to CHAN, exiting", g_side);
            send_control(MSG_TERM);
            exit(0);
        }
        if (in.type != MSG_DATA) {
            enc_log("ignoring unexpected message type %d from P%d", in.type, g_side);
            continue;
        }

        int textlen = in.len > MAX_TEXT ? MAX_TEXT : in.len;
        checksum_hex(in.data, (size_t)textlen, csum);

        memset(&frame, 0, sizeof frame);
        frame.type = MSG_DATA;
        memcpy(frame.data, in.data, (size_t)textlen);
        memcpy(frame.data + textlen, csum, CSUM_LEN);
        frame.len = textlen + CSUM_LEN;
        frame.data[frame.len] = '\0';

        int delivered = 0;
        for (long long attempt = 1; attempt <= g_max_attempts; attempt++) {
            if (attempt == 1)
                enc_log("\"%.*s\" + checksum %s -> CHAN (attempt 1/%d)",
                        textlen, in.data, csum, g_max_attempts);
            send_to_chan(&frame);
            wait_reply();

            if (g_last_reply == MSG_ACK) {
                enc_log("ACK received (attempt %lld/%d)", attempt, g_max_attempts);
                delivered = 1;
                break;
            }
            if (attempt < g_max_attempts)
                enc_log("NACK, resending (%lld/%d)", attempt + 1, g_max_attempts);
            else
                enc_log("NACK, giving up after %d attempts -> telling P%d it failed",
                        g_max_attempts, g_side);
        }

        if (!delivered) {
            memset(&out, 0, sizeof out);
            out.type = MSG_FAIL;
            out.len = textlen;
            out.attempts = g_max_attempts;
            memcpy(out.data, in.data, (size_t)textlen);
            out.data[textlen] = '\0';
            send_to_p(&out);
        }
    }
    return NULL;
}

static void *rx_loop(void *arg)
{
    (void)arg;
    msg_t in, out;
    char expect[CSUM_LEN + 1];

    for (;;) {
        if (slot_recv(g_cedge, SLOT_UP, &in) < 0)
            ipc_gone();

        switch (in.type) {
        case MSG_ACK:
        case MSG_NACK:
            g_last_reply = in.type;
            if (sem_post(&g_reply_sem) == -1) {
                perror("sem_post");
                exit(1);
            }
            break;

        case MSG_TERM:
            enc_log("TERM from CHAN -> forwarding to P%d, exiting", g_side);
            memset(&out, 0, sizeof out);
            out.type = MSG_TERM;
            send_to_p(&out);
            exit(0);

        case MSG_DATA: {
            if (in.len < CSUM_LEN) {
                enc_log("frame shorter than a checksum -> NACK");
                send_control(MSG_NACK);
                break;
            }
            int textlen = in.len - CSUM_LEN;
            checksum_hex(in.data, (size_t)textlen, expect);
            if (memcmp(expect, in.data + textlen, CSUM_LEN) != 0) {
                enc_log("checksum mismatch (computed %s, received %.*s) -> NACK",
                        expect, CSUM_LEN, in.data + textlen);
                send_control(MSG_NACK);
                break;
            }
            enc_log("checksum OK -> deliver to P%d, ACK", g_side);
            memset(&out, 0, sizeof out);
            out.type = MSG_DATA;
            out.len = textlen;
            memcpy(out.data, in.data, (size_t)textlen);
            out.data[textlen] = '\0';
            send_to_p(&out);
            send_control(MSG_ACK);
            break;
        }

        default:
            enc_log("ignoring unexpected message type %d from CHAN", in.type);
            break;
        }
    }
    return NULL;
}

void enc_main(int side, int max_attempts, const edge_handle_t edges[NUM_EDGES])
{
    g_side = side;
    g_max_attempts = max_attempts;
    g_pedge = &edges[side == 1 ? EDGE_P1_ENC1 : EDGE_ENC2_P2];
    g_cedge = &edges[side == 1 ? EDGE_ENC1_CHAN : EDGE_CHAN_ENC2];

    if (sem_init(&g_reply_sem, 0, 0) == -1) {
        perror("sem_init");
        exit(1);
    }

    pthread_t rx;
    int err = pthread_create(&rx, NULL, rx_loop, NULL);
    if (err != 0) {
        fprintf(stderr, "[ENC%d] pthread_create: %s\n", side, strerror(err));
        exit(1);
    }

    tx_loop(NULL);
    exit(0);
}

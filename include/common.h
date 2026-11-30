#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>

#define MAX_TEXT 256
#define CSUM_LEN 8

enum msg_type { MSG_DATA, MSG_ACK, MSG_NACK, MSG_TERM, MSG_FAIL };

typedef struct {
    int  type;
    int  len;
    int  attempts;
    char data[MAX_TEXT + CSUM_LEN + 1];
} msg_t;

typedef struct {
    msg_t down;
    msg_t up;
} edge_t;

enum edge_id {
    EDGE_P1_ENC1,
    EDGE_ENC1_CHAN,
    EDGE_CHAN_ENC2,
    EDGE_ENC2_P2,
    NUM_EDGES
};

enum sem_id {
    DOWN_EMPTY,
    DOWN_FULL,
    UP_EMPTY,
    UP_FULL,
    NUM_SEMS
};

enum slot_dir { SLOT_DOWN, SLOT_UP };

typedef struct {
    int     shmid;
    int     semid;
    edge_t *shm;
} edge_handle_t;

int  ipc_create_all(edge_handle_t h[NUM_EDGES]);

int  ipc_attach_edge(int edge, edge_handle_t *h);

void ipc_remove_all(edge_handle_t h[NUM_EDGES]);

int  sem_down(int semid, int idx);
int  sem_up(int semid, int idx);

int  slot_send(const edge_handle_t *h, int dir, const msg_t *m);
int  slot_recv(const edge_handle_t *h, int dir, msg_t *out);

void enc_main(int side, int max_attempts, const edge_handle_t edges[NUM_EDGES])
    __attribute__((noreturn));
void chan_main(double p, const edge_handle_t edges[NUM_EDGES])
    __attribute__((noreturn));

int  chan_corrupt(msg_t *m, double p, unsigned int *seed);

#endif

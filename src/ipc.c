#include "common.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/sem.h>
#include <sys/shm.h>
#include <sys/types.h>

union semun {
    int              val;
    struct semid_ds *buf;
    unsigned short  *array;
};

static int edge_keys(int edge, key_t *shm_key, key_t *sem_key)
{
    *shm_key = ftok(".", 'A' + edge);
    *sem_key = ftok(".", 'a' + edge);
    if (*shm_key == (key_t)-1 || *sem_key == (key_t)-1) {
        perror("ftok(\".\")");
        return -1;
    }
    return 0;
}

static void report_create_error(const char *what, key_t key)
{
    if (errno == EEXIST) {
        fprintf(stderr,
                "start: a %s with key 0x%08x already exists.\n"
                "       Another ./start is running, or a previous run was killed\n"
                "       and left IPC objects behind. Inspect them with 'ipcs -m -s'\n"
                "       and remove leftovers with 'ipcrm -M <key>' / 'ipcrm -S <key>'\n"
                "       (or run 'make ipcclean' from the project directory).\n",
                what, (unsigned)key);
    } else {
        fprintf(stderr, "start: cannot create %s (key 0x%08x): %s\n",
                what, (unsigned)key, strerror(errno));
    }
}

int ipc_create_all(edge_handle_t h[NUM_EDGES])
{
    for (int i = 0; i < NUM_EDGES; i++) {
        h[i].shmid = -1;
        h[i].semid = -1;
        h[i].shm   = NULL;
    }

    for (int i = 0; i < NUM_EDGES; i++) {
        key_t shm_key, sem_key;
        if (edge_keys(i, &shm_key, &sem_key) < 0)
            goto fail;

        h[i].shmid = shmget(shm_key, sizeof(edge_t), IPC_CREAT | IPC_EXCL | 0600);
        if (h[i].shmid == -1) {
            report_create_error("shared memory segment", shm_key);
            goto fail;
        }

        h[i].semid = semget(sem_key, NUM_SEMS, IPC_CREAT | IPC_EXCL | 0600);
        if (h[i].semid == -1) {
            report_create_error("semaphore set", sem_key);
            goto fail;
        }

        void *addr = shmat(h[i].shmid, NULL, 0);
        if (addr == (void *)-1) {
            perror("start: shmat");
            goto fail;
        }
        h[i].shm = addr;
        memset(h[i].shm, 0, sizeof(edge_t));

        unsigned short init[NUM_SEMS];
        init[DOWN_EMPTY] = 1;
        init[DOWN_FULL]  = 0;
        init[UP_EMPTY]   = 1;
        init[UP_FULL]    = 0;
        union semun arg;
        arg.array = init;
        if (semctl(h[i].semid, 0, SETALL, arg) == -1) {
            perror("start: semctl(SETALL)");
            goto fail;
        }
    }
    return 0;

fail:
    ipc_remove_all(h);
    return -1;
}

int ipc_attach_edge(int edge, edge_handle_t *h)
{
    key_t shm_key, sem_key;

    h->shmid = -1;
    h->semid = -1;
    h->shm   = NULL;

    if (edge < 0 || edge >= NUM_EDGES || edge_keys(edge, &shm_key, &sem_key) < 0)
        return -1;

    h->shmid = shmget(shm_key, 0, 0);
    if (h->shmid == -1)
        return -1;
    h->semid = semget(sem_key, 0, 0);
    if (h->semid == -1)
        return -1;

    struct shmid_ds ds;
    if (shmctl(h->shmid, IPC_STAT, &ds) == -1 || ds.shm_segsz < sizeof(edge_t))
        return -1;

    void *addr = shmat(h->shmid, NULL, 0);
    if (addr == (void *)-1)
        return -1;
    h->shm = addr;
    return 0;
}

void ipc_remove_all(edge_handle_t h[NUM_EDGES])
{
    for (int i = 0; i < NUM_EDGES; i++) {
        if (h[i].shm != NULL) {
            shmdt(h[i].shm);
            h[i].shm = NULL;
        }
        if (h[i].shmid != -1) {
            if (shmctl(h[i].shmid, IPC_RMID, NULL) == -1)
                perror("shmctl(IPC_RMID)");
            h[i].shmid = -1;
        }
        if (h[i].semid != -1) {
            if (semctl(h[i].semid, 0, IPC_RMID) == -1)
                perror("semctl(IPC_RMID)");
            h[i].semid = -1;
        }
    }
}

static int sem_change(int semid, int idx, short delta)
{
    struct sembuf op;
    op.sem_num = (unsigned short)idx;
    op.sem_op  = delta;
    op.sem_flg = 0;

    for (;;) {
        if (semop(semid, &op, 1) == 0)
            return 0;
        if (errno == EINTR)
            continue;
        if (errno != EIDRM && errno != EINVAL)
            perror("semop");
        return -1;
    }
}

int sem_down(int semid, int idx) { return sem_change(semid, idx, -1); }
int sem_up(int semid, int idx)   { return sem_change(semid, idx, +1); }

static void sanitize(msg_t *m)
{
    if (m->len < 0)
        m->len = 0;
    if (m->len > MAX_TEXT + CSUM_LEN)
        m->len = MAX_TEXT + CSUM_LEN;
    m->data[m->len] = '\0';
}

int slot_send(const edge_handle_t *h, int dir, const msg_t *m)
{
    int empty = (dir == SLOT_DOWN) ? DOWN_EMPTY : UP_EMPTY;
    int full  = (dir == SLOT_DOWN) ? DOWN_FULL  : UP_FULL;
    msg_t *slot = (dir == SLOT_DOWN) ? &h->shm->down : &h->shm->up;

    if (sem_down(h->semid, empty) < 0)
        return -1;
    *slot = *m;
    sanitize(slot);
    return sem_up(h->semid, full);
}

int slot_recv(const edge_handle_t *h, int dir, msg_t *out)
{
    int empty = (dir == SLOT_DOWN) ? DOWN_EMPTY : UP_EMPTY;
    int full  = (dir == SLOT_DOWN) ? DOWN_FULL  : UP_FULL;
    const msg_t *slot = (dir == SLOT_DOWN) ? &h->shm->down : &h->shm->up;

    if (sem_down(h->semid, full) < 0)
        return -1;
    *out = *slot;
    sanitize(out);
    sem_up(h->semid, empty);
    return 0;
}

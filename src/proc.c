#include "common.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int           g_side;
static edge_handle_t g_edge;

static atomic_flag   g_exiting = ATOMIC_FLAG_INIT;

__attribute__((noreturn))
static void finish(const char *line)
{
    if (atomic_flag_test_and_set(&g_exiting))
        pthread_exit(NULL);
    if (line != NULL)
        printf("%s\n", line);
    fflush(stdout);
    _exit(0);
}

static void usage(void)
{
    fputs("Usage: ./proc <1|2>\n", stderr);
    exit(1);
}

static void *recv_loop(void *arg)
{
    (void)arg;
    int peer = 3 - g_side;
    msg_t m;

    for (;;) {
        if (slot_recv(&g_edge, SLOT_UP, &m) < 0)
            finish("[System shut down]");

        switch (m.type) {
        case MSG_DATA:
            printf("[P%d]: %s\n", peer, m.data);
            fflush(stdout);
            break;
        case MSG_FAIL:
            if (m.attempts > 0)
                printf("[!] Message \"%s\" was not delivered after %d attempt%s.\n",
                       m.data, m.attempts, m.attempts == 1 ? "" : "s");
            else
                printf("[!] Message \"%s\" was not delivered after all attempts.\n",
                       m.data);
            fflush(stdout);
            break;
        case MSG_TERM:
            finish("[Peer terminated the system]");
        default:
            break;
        }
    }
    return NULL;
}

static void send_down(const msg_t *m)
{
    if (slot_send(&g_edge, SLOT_DOWN, m) < 0)
        finish("[System shut down]");
}

static void wait_term_taken(void)
{
    if (sem_down(g_edge.semid, DOWN_EMPTY) == 0)
        sem_up(g_edge.semid, DOWN_EMPTY);
}

static void input_loop(void)
{
    char  line[MAX_TEXT + 2];
    msg_t m;

    while (fgets(line, sizeof line, stdin) != NULL) {
        size_t len = strcspn(line, "\n");

        if (line[len] == '\n') {
            line[len] = '\0';
        } else if (len > MAX_TEXT) {
            int c;
            while ((c = getchar()) != '\n' && c != EOF)
                ;
            len = MAX_TEXT;
            line[len] = '\0';
            fprintf(stderr, "[!] Line longer than %d characters, truncated.\n",
                    MAX_TEXT);
        }
        if (len > 0 && line[len - 1] == '\r')
            line[--len] = '\0';

        if (len == 0)
            continue;

        memset(&m, 0, sizeof m);
        if (strcmp(line, "TERM") == 0) {
            m.type = MSG_TERM;
            send_down(&m);
            printf("Terminating system...\n");
            fflush(stdout);
            wait_term_taken();
            finish(NULL);
        }

        m.type = MSG_DATA;
        m.len = (int)len;
        memcpy(m.data, line, len);
        send_down(&m);
    }
}

int main(int argc, char **argv)
{
    if (argc != 2 || (strcmp(argv[1], "1") != 0 && strcmp(argv[1], "2") != 0))
        usage();
    g_side = argv[1][0] - '0';

    if (ipc_attach_edge(g_side == 1 ? EDGE_P1_ENC1 : EDGE_ENC2_P2, &g_edge) < 0) {
        fputs("System is not running. Start ./start first.\n", stderr);
        return 1;
    }

    pthread_t rx;
    int err = pthread_create(&rx, NULL, recv_loop, NULL);
    if (err != 0) {
        fprintf(stderr, "[P%d] pthread_create: %s\n", g_side, strerror(err));
        return 1;
    }

    input_loop();
    pthread_exit(NULL);
}

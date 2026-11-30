#include "common.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define NUM_CHILDREN 3

static const char *const child_name[NUM_CHILDREN] = { "ENC1", "ENC2", "CHAN" };

static volatile pid_t        g_child[NUM_CHILDREN];
static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
    for (int i = 0; i < NUM_CHILDREN; i++) {
        pid_t pid = g_child[i];
        if (pid > 0)
            kill(pid, SIGTERM);
    }
}

static void usage(void)
{
    fputs("Usage: ./start -p <probability 0..1> -n <attempts >= 1>\n", stderr);
    exit(1);
}

static int parse_probability(const char *s, double *out)
{
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end != '\0' || errno != 0 || isnan(v) || v < 0.0 || v > 1.0)
        return -1;
    *out = v;
    return 0;
}

static int parse_attempts(const char *s, int *out)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || errno != 0 || v < 1 || v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

static void parse_args(int argc, char **argv, double *p, int *n)
{
    int have_p = 0, have_n = 0, opt;

    while ((opt = getopt(argc, argv, "p:n:")) != -1) {
        switch (opt) {
        case 'p':
            if (parse_probability(optarg, p) < 0)
                usage();
            have_p = 1;
            break;
        case 'n':
            if (parse_attempts(optarg, n) < 0)
                usage();
            have_n = 1;
            break;
        default:
            usage();
        }
    }
    if (!have_p || !have_n || optind != argc)
        usage();
}

static void install_handlers(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
}

static void stop_signals(sigset_t *set)
{
    sigemptyset(set);
    sigaddset(set, SIGINT);
    sigaddset(set, SIGTERM);
    sigaddset(set, SIGHUP);
}

static void kill_children(void)
{
    for (int i = 0; i < NUM_CHILDREN; i++)
        if (g_child[i] > 0)
            kill(g_child[i], SIGTERM);
}

static int child_index(pid_t pid)
{
    for (int i = 0; i < NUM_CHILDREN; i++)
        if (g_child[i] == pid)
            return i;
    return -1;
}

static int fork_children(double p, int n, const edge_handle_t edges[NUM_EDGES])
{
    sigset_t stopset, oldset;
    int started = 0;

    stop_signals(&stopset);

    for (int i = 0; i < NUM_CHILDREN && !g_stop; i++) {
        sigprocmask(SIG_BLOCK, &stopset, &oldset);
        fflush(NULL);

        pid_t pid = fork();
        if (pid == 0) {
            signal(SIGINT, SIG_DFL);
            signal(SIGTERM, SIG_DFL);
            signal(SIGHUP, SIG_DFL);
            sigprocmask(SIG_SETMASK, &oldset, NULL);
            switch (i) {
            case 0:  enc_main(1, n, edges);
            case 1:  enc_main(2, n, edges);
            default: chan_main(p, edges);
            }
        }
        if (pid == -1) {
            perror("start: fork");
            g_stop = 1;
        } else {
            g_child[i] = pid;
            started++;
        }
        sigprocmask(SIG_SETMASK, &oldset, NULL);
    }
    return started;
}

int main(int argc, char **argv)
{
    double p = 0.0;
    int n = 0;
    edge_handle_t edges[NUM_EDGES];

    parse_args(argc, argv, &p, &n);

    install_handlers();

    if (ipc_create_all(edges) < 0)
        return 1;

    int alive = fork_children(p, n, edges);

    if (!g_stop) {
        printf("System started (p=%g, N=%d)\n", p, n);
        printf("  ENC1 pid=%d, ENC2 pid=%d, CHAN pid=%d\n",
               (int)g_child[0], (int)g_child[1], (int)g_child[2]);
        printf("  Run \"./proc 1\" and \"./proc 2\" in two other terminals "
               "(from this directory).\n");
        printf("  Type TERM in either of them (or press Ctrl+C here) to stop.\n");
        fflush(stdout);
    } else {
        kill_children();
    }

    int announced = 0, abnormal = 0;
    sigset_t stopset, oldset;
    stop_signals(&stopset);

    while (alive > 0) {
        int status;
        pid_t pid = waitpid(-1, &status, 0);

        if (pid == -1) {
            if (errno == EINTR) {
                if (g_stop && !announced) {
                    fprintf(stderr, "\n[start] stop signal received: stopping ENC1, ENC2, CHAN\n");
                    announced = 1;
                }
                continue;
            }
            if (errno != ECHILD)
                perror("start: waitpid");
            break;
        }

        sigprocmask(SIG_BLOCK, &stopset, &oldset);
        int i = child_index(pid);
        if (i >= 0)
            g_child[i] = 0;
        sigprocmask(SIG_SETMASK, &oldset, NULL);
        if (i < 0)
            continue;
        alive--;

        int clean = WIFEXITED(status) && WEXITSTATUS(status) == 0;
        if (clean) {
            fprintf(stderr, "[start] %s (pid %d) exited\n", child_name[i], (int)pid);
        } else {
            if (WIFSIGNALED(status))
                fprintf(stderr, "[start] %s (pid %d) was killed by signal %d\n",
                        child_name[i], (int)pid, WTERMSIG(status));
            else
                fprintf(stderr, "[start] %s (pid %d) exited with status %d\n",
                        child_name[i], (int)pid, WEXITSTATUS(status));
            if (!g_stop && !abnormal) {
                fprintf(stderr, "[start] shutting the remaining processes down\n");
                abnormal = 1;
                kill_children();
            }
        }
    }

    ipc_remove_all(edges);
    printf("All IPC structures released.\n");
    fflush(stdout);
    return (g_stop || abnormal) ? 1 : 0;
}

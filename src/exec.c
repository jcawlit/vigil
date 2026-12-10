/* exec.c — fork()/execvp() with captured output and a hard timeout. */
#include "exec.h"
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void child_exec(char *const argv[], int wfd)
{
    int devnull = open("/dev/null", O_RDONLY);
    if (devnull >= 0) {
        if (dup2(devnull, STDIN_FILENO) < 0)
            _exit(126);
        if (devnull != STDIN_FILENO)
            close(devnull);
    }
    if (dup2(wfd, STDOUT_FILENO) < 0 || dup2(wfd, STDERR_FILENO) < 0)
        _exit(126);
    if (wfd != STDOUT_FILENO && wfd != STDERR_FILENO)
        close(wfd);
    /* Restore default signal dispositions the parent may have changed. */
    signal(SIGPIPE, SIG_DFL);
    execvp(argv[0], argv);
    _exit(127);
}

/* Wait for pid, killing it once the deadline passes. Returns raw wait status or -1. */
static int reap(pid_t pid, double deadline, int *timed_out)
{
    int st = 0;
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid)
            return st;
        if (w < 0 && errno != EINTR)
            return -1;
        if (vg_now_ms() >= deadline) {
            *timed_out = 1;
            kill(pid, SIGKILL);
            while (waitpid(pid, &st, 0) < 0)
                if (errno != EINTR)
                    return -1;
            return st;
        }
        vg_sleep_ms(5);
    }
}

int vg_run(char *const argv[], int timeout_ms, char *out, size_t cap, int *exit_status)
{
    int pfd[2];
    if (cap == 0 || argv == NULL || argv[0] == NULL)
        return VG_RUN_ERR;
    out[0] = '\0';
    if (pipe(pfd) != 0)
        return VG_RUN_ERR;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return VG_RUN_ERR;
    }
    if (pid == 0) {
        close(pfd[0]);
        child_exec(argv, pfd[1]);
    }
    close(pfd[1]);
    if (vg_set_nonblock(pfd[0]) != 0) {
        /* still works with blocking reads guarded by poll */
    }

    double deadline = vg_now_ms() + timeout_ms;
    size_t used = 0;
    int timed_out = 0;
    for (;;) {
        int left = (int)(deadline - vg_now_ms());
        if (left <= 0) {
            timed_out = 1;
            break;
        }
        struct pollfd p = {pfd[0], POLLIN, 0};
        int pr = poll(&p, 1, left);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0) {
            timed_out = 1;
            break;
        }
        char tmp[4096];
        ssize_t n = read(pfd[0], tmp, sizeof tmp);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            break;
        }
        if (n == 0)
            break;
        size_t room = cap - 1 - used;
        size_t take = (size_t)n < room ? (size_t)n : room;
        memcpy(out + used, tmp, take);
        used += take;
    }
    out[used] = '\0';
    close(pfd[0]);

    if (timed_out)
        deadline = vg_now_ms(); /* kill immediately */
    int st = reap(pid, deadline + (timed_out ? 0 : 2000), &timed_out);
    if (timed_out)
        return VG_RUN_TIMEOUT;
    if (st < 0)
        return VG_RUN_ERR;
    if (exit_status)
        *exit_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
    return VG_RUN_OK;
}

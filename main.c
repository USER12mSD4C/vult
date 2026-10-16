#include "shell.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <poll.h>
#include <errno.h>
#include <string.h>
#include <fcntl.h>
#include <sys/inotify.h>
#include <sys/wait.h>
#include <pty.h>
#include <sys/ioctl.h>

static struct shell *g_shell;

static void signal_handler(int sig) {
    if (sig == SIGUSR1) {
        g_shell->reload = 1;
    } else {
        g_shell->running = 0;
    }
}

static void handle_inotify(struct shell *shell) {
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));

    for (;;) {
        ssize_t len = read(shell->inotify_fd, buf, sizeof(buf));
        if (len <= 0) {
            break;
        }

        for (char *ptr = buf; ptr < buf + len;) {
            struct inotify_event *ev = (struct inotify_event *)ptr;

            if (ev->wd == shell->inotify_wd && ev->len > 0 &&
                strcmp(ev->name, shell->config_name) == 0) {
                scene_load(shell);
            }

            ptr += sizeof(struct inotify_event) + ev->len;
        }
    }
}

static void source_spawn(struct shell *shell, struct source *s) {
    int mfd, sfd;

    if (openpty(&mfd, &sfd, NULL, NULL, NULL) != 0) {
        return;
    }

    pid_t pid = fork();

    if (pid == 0) {
        if (s->output_idx >= 0 && s->output_idx < shell->output_count) {
            setenv("VULT_OUTPUT", shell->outputs[s->output_idx].name, 1);
        }
        setenv("TERM", "dumb", 1);
        setenv("NO_COLOR", "1", 1);
        setenv("CLICOLOR", "0", 1);
        setenv("ANSI_COLORS_DISABLED", "1", 1);
        setsid();
        ioctl(sfd, TIOCSCTTY, 0);
        dup2(sfd, STDOUT_FILENO);
        close(mfd);
        close(sfd);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        execl("/bin/sh", "sh", "-c", s->cmd, (char *)NULL);
        _exit(127);
    }

    close(sfd);

    if (pid < 0) {
        close(mfd);
        return;
    }

    int flags = fcntl(mfd, F_GETFL, 0);
    fcntl(mfd, F_SETFL, flags | O_NONBLOCK);

    s->fd = mfd;
    s->pid = pid;
    s->buf_len = 0;

    int64_t now = now_ms();

    if (s->is_stream) {
        s->deadline = 0;
    } else if (s->interval > 0) {
        s->deadline = now + s->interval;
    } else {
        s->deadline = 0;
    }

    (void)shell;
}

void sources_stop_all(struct shell *shell) {
    for (int i = 0; i < MAX_SOURCES; i++) {
        struct source *s = &shell->sources[i];
        if (!s->used) {
            continue;
        }
        if (s->fd >= 0) {
            close(s->fd);
        }
        if (s->pid > 0) {
            kill(s->pid, SIGTERM);
        }
        s->used = 0;
        s->fd = -1;
        s->pid = -1;
    }

    while (waitpid(-1, NULL, WNOHANG) > 0) {
    }
}

void sources_sync_output(struct shell *shell, struct output *output) {
    int oidx = (int)(output - shell->outputs);

    for (int i = 0; i < MAX_SOURCES; i++) {
        struct source *s = &shell->sources[i];
        if (!s->used || s->output_idx != oidx) {
            continue;
        }

        int keep = 0;
        if (s->node_idx < output->node_count) {
            struct node *n = &output->nodes[s->node_idx];
            if (n->cmd[0] && strcmp(n->cmd, s->cmd) == 0 &&
                n->interval == s->interval && n->is_stream == s->is_stream) {
                keep = 1;
            }
        }

        if (!keep) {
            if (s->fd >= 0) {
                close(s->fd);
            }
            if (s->pid > 0) {
                kill(s->pid, SIGTERM);
            }
            s->used = 0;
            s->fd = -1;
            s->pid = -1;
        }
    }

    for (int k = 0; k < output->node_count; k++) {
        struct node *n = &output->nodes[k];
        if (!n->cmd[0]) {
            continue;
        }

        int found = 0;
        for (int i = 0; i < MAX_SOURCES; i++) {
            if (shell->sources[i].used && shell->sources[i].output_idx == oidx &&
                shell->sources[i].node_idx == k) {
                found = 1;
                break;
            }
        }

        if (found) {
            continue;
        }

        for (int i = 0; i < MAX_SOURCES; i++) {
            struct source *s = &shell->sources[i];
            if (s->used) {
                continue;
            }

            s->used = 1;
            s->fd = -1;
            s->pid = -1;
            s->output_idx = oidx;
            s->node_idx = k;
            s->is_stream = n->is_stream;
            s->interval = n->interval;
            strncpy(s->cmd, n->cmd, CMD_LEN - 1);
            s->cmd[CMD_LEN - 1] = '\0';
            s->buf_len = 0;
            source_spawn(shell, s);
            break;
        }
    }
}

void sources_rebuild(struct shell *shell) {
    sources_stop_all(shell);

    for (int i = 0; i < shell->output_count; i++) {
        if (shell->outputs[i].configured) {
            sources_sync_output(shell, &shell->outputs[i]);
        }
    }
}

void sources_tick(struct shell *shell, int64_t now) {
    for (int i = 0; i < MAX_SOURCES; i++) {
        struct source *s = &shell->sources[i];

        if (!s->used || s->fd >= 0 || s->deadline == 0 || now < s->deadline) {
            continue;
        }

        source_spawn(shell, s);
    }
}

static void source_apply_line(struct shell *shell, struct source *s, const char *line, size_t len) {
    if (s->output_idx < 0 || s->output_idx >= shell->output_count) {
        return;
    }

    struct output *output = &shell->outputs[s->output_idx];

    if (s->node_idx < 0 || s->node_idx >= output->node_count) {
        return;
    }

    struct node *n = &output->nodes[s->node_idx];

    if (n->data_ref != LUA_NOREF) {
        char tmp[4096];
        size_t copy = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
        memcpy(tmp, line, copy);
        tmp[copy] = '\0';
        scene_data(shell, output, n, tmp);
        return;
    }

    size_t copy = len < TEXT_LEN - 1 ? len : TEXT_LEN - 1;

    memcpy(n->text, line, copy);
    n->text[copy] = '\0';
    scene_text_changed(shell, output, n);
}

static int sanitize_ansi(char *buf, int len) {
    int r = 0, w = 0;

    while (r < len) {
        unsigned char c = (unsigned char)buf[r];

        if (c != 0x1b) {
            buf[w++] = buf[r++];
            continue;
        }

        r++;
        if (r >= len) {
            break;
        }

        unsigned char t = (unsigned char)buf[r];

        if (t == '[') {
            r++;
            while (r < len) {
                unsigned char f = (unsigned char)buf[r++];
                if (f >= 0x40 && f <= 0x7e) {
                    break;
                }
            }
        } else if (t == ']') {
            r++;
            while (r < len) {
                unsigned char f = (unsigned char)buf[r++];
                if (f == 0x07) {
                    break;
                }
                if (f == 0x1b && r < len && buf[r] == '\\') {
                    r++;
                    break;
                }
            }
        }
    }

    return w;
}

static void source_drain_buffer(struct shell *shell, struct source *s) {
    s->buf_len = sanitize_ansi(s->buf, s->buf_len);
    int start = 0;

    for (int i = 0; i < s->buf_len; i++) {
        if (s->buf[i] == '\n') {
            source_apply_line(shell, s, s->buf + start, (size_t)(i - start));
            start = i + 1;
        }
    }

    if (start > 0) {
        memmove(s->buf, s->buf + start, (size_t)(s->buf_len - start));
        s->buf_len -= start;
    }
}

void sources_event(struct shell *shell, int fd) {
    struct source *s = NULL;

    for (int i = 0; i < MAX_SOURCES; i++) {
        if (shell->sources[i].used && shell->sources[i].fd == fd) {
            s = &shell->sources[i];
            break;
        }
    }

    if (!s) {
        return;
    }

    char tmp[512];

    for (;;) {
        ssize_t r = read(s->fd, tmp, sizeof(tmp));

        if (r > 0) {
            for (ssize_t t = 0; t < r; t++) {
                if (tmp[t] == '\r') {
                    continue;
                }
                if (s->buf_len < (int)sizeof(s->buf) - 1) {
                    s->buf[s->buf_len++] = tmp[t];
                }
            }
            source_drain_buffer(shell, s);
            continue;
        }

        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        }

        close(s->fd);
        s->fd = -1;
        s->buf_len = 0;

        if (s->is_stream) {
            s->deadline = now_ms();
        }

        return;
    }
}

int shell_init(struct shell *shell) {
    g_shell = shell;

    if (wl_init(shell) < 0) {
        return -1;
    }

    if (render_init(shell) < 0) {
        return -1;
    }

    if (scene_init(shell) < 0) {
        return -1;
    }

    scene_load(shell);

    if (wl_create_overlays(shell) < 0) {
        return -1;
    }

    struct sigaction sa = {
        .sa_handler = signal_handler,
        .sa_flags = 0
    };
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    signal(SIGCHLD, SIG_DFL);

    shell->running = 1;
    return 0;
}

void shell_run(struct shell *shell) {
    int wl_fd = wl_display_get_fd(shell->display);

    while (shell->running) {
        if (shell->reload) {
            shell->reload = 0;
            scene_load(shell);
        }

        while (wl_display_prepare_read(shell->display) != 0) {
            wl_display_dispatch_pending(shell->display);
        }

        if (wl_display_flush(shell->display) == -1 && errno != EAGAIN) {
            wl_display_cancel_read(shell->display);
            break;
        }

        struct pollfd pfds[2 + MAX_SOURCES];
        int nfd = 0;

        pfds[nfd].fd = wl_fd;
        pfds[nfd].events = POLLIN;
        pfds[nfd].revents = 0;
        nfd++;

        pfds[nfd].fd = shell->inotify_fd;
        pfds[nfd].events = POLLIN;
        pfds[nfd].revents = 0;
        nfd++;

        for (int i = 0; i < MAX_SOURCES; i++) {
            if (shell->sources[i].used && shell->sources[i].fd >= 0) {
                pfds[nfd].fd = shell->sources[i].fd;
                pfds[nfd].events = POLLIN;
                pfds[nfd].revents = 0;
                nfd++;
            }
        }

        int64_t now = now_ms();
        int timeout = scene_next_timeout(shell, now);

        for (int i = 0; i < MAX_SOURCES; i++) {
            struct source *s = &shell->sources[i];
            if (!s->used || s->fd >= 0 || s->deadline == 0) {
                continue;
            }
            int64_t dt = s->deadline - now;
            if (dt < 0) {
                dt = 0;
            }
            if (timeout < 0 || (int)dt < timeout) {
                timeout = (int)dt;
            }
        }

        int ret = poll(pfds, (nfds_t)nfd, timeout);

        if (ret < 0) {
            wl_display_cancel_read(shell->display);
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (pfds[0].revents & POLLIN) {
            wl_display_read_events(shell->display);
        } else {
            wl_display_cancel_read(shell->display);
        }

        if (pfds[0].revents & (POLLERR | POLLHUP)) {
            break;
        }

        if (pfds[1].revents & POLLIN) {
            handle_inotify(shell);
        }

        for (int i = 2; i < nfd; i++) {
            if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) {
                sources_event(shell, pfds[i].fd);
            }
        }

        wl_display_dispatch_pending(shell->display);

        now = now_ms();
        sources_tick(shell, now);
        scene_anim_tick(shell, now);

        while (waitpid(-1, NULL, WNOHANG) > 0) {
        }

        for (int i = 0; i < shell->output_count; i++) {
            struct output *o = &shell->outputs[i];
            if (o->region_dirty) {
                wl_update_input_region(o);
            }
            if (o->reserve_region_dirty) {
                wl_update_reserve_input_region(o);
            }
        }

        for (int i = 0; i < shell->output_count; i++) {
            render_frame(&shell->outputs[i]);
        }
    }
}

void shell_cleanup(struct shell *shell) {
    sources_stop_all(shell);
    scene_cleanup(shell);
    render_cleanup(shell);
    wl_cleanup(shell);
}

static struct shell shell_storage;

int main(void) {
    struct shell *shell = &shell_storage;

    if (shell_init(shell) < 0) {
        fprintf(stderr, "vult-overlay: init failed\n");
        shell_cleanup(shell);
        return 1;
    }

    shell_run(shell);
    shell_cleanup(shell);

    return 0;
}

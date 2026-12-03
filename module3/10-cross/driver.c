#include "driver.h"
#include "protocol.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/timerfd.h>
#include <unistd.h>

/* Сколько секунд осталось до срабатывания таймера (с округлением вверх). */
static uint32_t time_left(int timer_fd)
{
    struct itimerspec spec;

    if (timerfd_gettime(timer_fd, &spec) < 0)
        return 0;
    return (uint32_t)(spec.it_value.tv_sec + (spec.it_value.tv_nsec > 0));
}

static struct reply handle_request(const struct request *req, int timer_fd,
                                   int *busy)
{
    struct reply rep = { .type = REP_AVAILABLE, .seq = req->seq, .seconds = 0 };

    if (*busy) {
        /* И на send_task, и на get_status занятый водитель отвечает Busy. */
        rep.type = REP_BUSY;
        rep.seconds = time_left(timer_fd);
    } else if (req->type == REQ_TASK) {
        /* Одноразовый таймер: it_interval нулевой. */
        struct itimerspec spec = { .it_value = { .tv_sec = req->seconds } };

        if (timerfd_settime(timer_fd, 0, &spec, NULL) < 0) {
            rep.type = REP_ERROR;
        } else {
            *busy = 1;
            rep.type = REP_ACCEPTED;
        }
    }
    return rep;
}

static int watch(int epoll_fd, int fd)
{
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = fd };

    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev);
}

int driver_run(int request_fd, int reply_fd)
{
    int busy = 0;
    int status = EXIT_FAILURE;
    int timer_fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    int epoll_fd = epoll_create1(EPOLL_CLOEXEC);

    if (timer_fd < 0 || epoll_fd < 0 ||
        watch(epoll_fd, request_fd) < 0 || watch(epoll_fd, timer_fd) < 0) {
        perror("driver: init");
        goto out;
    }

    for (;;) {
        struct epoll_event events[2];
        int request_ready = 0;
        int i, n;

        /* Процесс спит в ядре, пока не придёт запрос или не сработает таймер. */
        n = epoll_wait(epoll_fd, events, 2, -1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("driver: epoll_wait");
            break;
        }

        /* Сначала таймер: если задача закончилась, водитель уже свободен. */
        for (i = 0; i < n; i++) {
            if (events[i].data.fd == timer_fd) {
                uint64_t expirations;
                if (read(timer_fd, &expirations, sizeof(expirations)) > 0)
                    busy = 0;
            } else {
                request_ready = 1;
            }
        }

        if (request_ready) {
            struct request req;
            struct reply rep;
            ssize_t got = read(request_fd, &req, sizeof(req));

            if (got == 0) { /* CLI закрыл pipe - завершаемся */
                status = EXIT_SUCCESS;
                break;
            }
            if (got != (ssize_t)sizeof(req)) {
                if (got < 0 && errno == EINTR)
                    continue;
                break;
            }

            rep = handle_request(&req, timer_fd, &busy);
            if (write(reply_fd, &rep, sizeof(rep)) != (ssize_t)sizeof(rep))
                break;
        }
    }

out:
    if (epoll_fd >= 0)
        close(epoll_fd);
    if (timer_fd >= 0)
        close(timer_fd);
    return status;
}

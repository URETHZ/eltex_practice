/* Опорный пункт: CLI, который создаёт водителей и управляет ими. */
#include "driver.h"
#include "protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LINE_SIZE 256
#define MAX_TASK_SECONDS 86400
#define REPLY_TIMEOUT_MS 1000
#define MAX_EVENTS 16

struct driver {
    pid_t pid;
    int request_fd;      /* пишем запросы */
    int reply_fd;        /* читаем ответы */
    uint32_t waiting;    /* seq ожидаемого ответа, 0 - не ждём */
    int answered;        /* ответ на текущий запрос получен */
    struct reply answer;
};

enum command { CMD_NONE, CMD_SEND_TASK, CMD_GET_STATUS, CMD_GET_DRIVERS };

static struct driver *drivers;
static size_t driver_count, driver_capacity;

static int epoll_fd = -1;
static int signal_fd = -1;
static sigset_t original_mask;

static enum command current = CMD_NONE; /* команда, ждущая ответов */
static size_t pending;                  /* сколько ответов ещё не пришло */
static long deadline;
static uint32_t last_seq;

static long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static int watch(int fd)
{
    struct epoll_event ev = { .events = EPOLLIN, .data.fd = fd };

    return epoll_ctl(epoll_fd, EPOLL_CTL_ADD, fd, &ev);
}

static struct driver *find_by_pid(pid_t pid)
{
    size_t i;

    for (i = 0; i < driver_count; i++)
        if (drivers[i].pid == pid)
            return &drivers[i];
    return NULL;
}

static void print_status(const struct reply *rep)
{
    switch (rep->type) {
    case REP_ACCEPTED:  printf("OK\n"); break;
    case REP_BUSY:      printf("Busy %u\n", rep->seconds); break;
    case REP_AVAILABLE: printf("Available\n"); break;
    default:            printf("Ошибка водителя\n"); break;
    }
}

/* Все ответы получены (или вышло время): печатаем результат команды. */
static void finish_command(void)
{
    size_t i;

    for (i = 0; i < driver_count; i++) {
        struct driver *d = &drivers[i];

        if (!d->answered && !d->waiting)
            continue; /* этого водителя не спрашивали */

        if (current == CMD_GET_DRIVERS)
            printf("%d ", (int)d->pid);
        if (d->answered)
            print_status(&d->answer);
        else
            printf("Водитель не отвечает\n");

        d->answered = 0;
        d->waiting = 0;
    }
    current = CMD_NONE;
    pending = 0;
}

/* Удаляет завершившегося водителя из списка. */
static void remove_driver(struct driver *d)
{
    size_t index = (size_t)(d - drivers);

    printf("Водитель %d завершился\n", (int)d->pid);
    if (d->waiting && !d->answered)
        pending--;

    close(d->request_fd);
    close(d->reply_fd); /* закрытый fd сам удаляется из epoll */

    memmove(d, d + 1, (driver_count - index - 1) * sizeof(*d));
    driver_count--;
}

/* Код дочернего процесса после fork(). Не возвращается. */
static void become_driver(int request_pipe[2], int reply_pipe[2])
{
    size_t i;
    int status;

    /*
     * Закрываем унаследованные дескрипторы других водителей, иначе они не
     * получат EOF, когда CLI закроет свою сторону pipe.
     */
    for (i = 0; i < driver_count; i++) {
        close(drivers[i].request_fd);
        close(drivers[i].reply_fd);
    }
    free(drivers);
    close(epoll_fd);
    close(signal_fd);
    close(request_pipe[1]);
    close(reply_pipe[0]);
    close(STDIN_FILENO); /* терминал читает только CLI */

    /* Ctrl+C приходит всей группе процессов; завершением управляет CLI. */
    signal(SIGINT, SIG_IGN);
    signal(SIGQUIT, SIG_IGN);
    signal(SIGPIPE, SIG_DFL);
    sigprocmask(SIG_SETMASK, &original_mask, NULL);

    status = driver_run(request_pipe[0], reply_pipe[1]);
    _exit(status);
}

static void create_driver(void)
{
    int request_pipe[2], reply_pipe[2];
    struct driver *d;
    pid_t pid;

    if (driver_count == driver_capacity) {
        size_t capacity = driver_capacity ? driver_capacity * 2 : 8;
        struct driver *grown = realloc(drivers, capacity * sizeof(*grown));

        if (!grown) {
            perror("realloc");
            return;
        }
        drivers = grown;
        driver_capacity = capacity;
    }

    if (pipe(request_pipe) < 0) {
        perror("pipe");
        return;
    }
    if (pipe(reply_pipe) < 0) {
        perror("pipe");
        close(request_pipe[0]);
        close(request_pipe[1]);
        return;
    }

    fflush(stdout); /* чтобы буфер не скопировался в дочерний процесс */
    pid = fork();
    if (pid == 0)
        become_driver(request_pipe, reply_pipe);

    close(request_pipe[0]);
    close(reply_pipe[1]);
    if (pid < 0) {
        perror("fork");
        close(request_pipe[1]);
        close(reply_pipe[0]);
        return;
    }

    /* CLI не должен блокироваться, даже если водитель остановлен. */
    if (fcntl(request_pipe[1], F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(reply_pipe[0], F_SETFL, O_NONBLOCK) < 0 ||
        watch(reply_pipe[0]) < 0) {
        perror("create_driver");
        close(request_pipe[1]);
        close(reply_pipe[0]);
        kill(pid, SIGKILL);
        return; /* процесс будет убран по SIGCHLD */
    }

    d = &drivers[driver_count++];
    memset(d, 0, sizeof(*d));
    d->pid = pid;
    d->request_fd = request_pipe[1];
    d->reply_fd = reply_pipe[0];

    printf("Создан водитель %d\n", (int)pid);
}

static void send_request(struct driver *d, uint32_t type, uint32_t seconds)
{
    struct request req = { .type = type, .seq = ++last_seq, .seconds = seconds };

    d->waiting = req.seq;
    d->answered = 0;

    /* При ошибке ответа не будет - сработает таймаут или EOF. */
    if (write(d->request_fd, &req, sizeof(req)) != (ssize_t)sizeof(req))
        perror("write");
    pending++;
}

static void read_reply(struct driver *d)
{
    struct reply rep;
    ssize_t n = read(d->reply_fd, &rep, sizeof(rep));

    if (n == (ssize_t)sizeof(rep)) {
        if (d->waiting == rep.seq && !d->answered) { /* не запоздавший */
            d->answer = rep;
            d->answered = 1;
            pending--;
        }
    } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
        remove_driver(d);
    }
}

/* Строго положительное целое число не больше max. */
static int parse_number(const char *text, long max, long *out)
{
    char *end;

    if (!text)
        return -1;
    errno = 0;
    *out = strtol(text, &end, 10);
    if (errno || end == text || *end != '\0' || *out < 1 || *out > max)
        return -1;
    return 0;
}

static void print_help(void)
{
    printf("Команды:\n"
           "  create_driver\n"
           "  send_task <pid> <task_timer>\n"
           "  get_status <pid>\n"
           "  get_drivers\n"
           "  help\n"
           "  exit\n");
}

/* Выполняет одну строку. Возвращает 1, если нужно выйти. */
static int execute(char *line)
{
    char *argv[4] = { NULL };
    char *token;
    int argc = 0;
    long pid = 0, seconds = 0;
    struct driver *d;
    size_t i;

    for (token = strtok(line, " \t\r"); token; token = strtok(NULL, " \t\r")) {
        if (argc < 4)
            argv[argc] = token;
        argc++;
    }
    if (argc == 0)
        return 0;

    if (strcmp(argv[0], "create_driver") == 0 && argc == 1) {
        create_driver();
    } else if (strcmp(argv[0], "get_drivers") == 0 && argc == 1) {
        if (driver_count == 0) {
            printf("Водителей нет\n");
            return 0;
        }
        current = CMD_GET_DRIVERS;
        for (i = 0; i < driver_count; i++)
            send_request(&drivers[i], REQ_STATUS, 0);
        deadline = now_ms() + REPLY_TIMEOUT_MS;
    } else if ((strcmp(argv[0], "send_task") == 0 && argc == 3) ||
               (strcmp(argv[0], "get_status") == 0 && argc == 2)) {
        int is_task = argc == 3;

        if (parse_number(argv[1], 0x7FFFFFFF, &pid) < 0 ||
            (is_task &&
             parse_number(argv[2], MAX_TASK_SECONDS, &seconds) < 0)) {
            printf("Неверный аргумент (task_timer: 1..%d)\n",
                   MAX_TASK_SECONDS);
            return 0;
        }
        d = find_by_pid((pid_t)pid);
        if (!d) {
            printf("Нет водителя с pid %ld\n", pid);
            return 0;
        }
        current = is_task ? CMD_SEND_TASK : CMD_GET_STATUS;
        send_request(d, is_task ? REQ_TASK : REQ_STATUS, (uint32_t)seconds);
        deadline = now_ms() + REPLY_TIMEOUT_MS;
    } else if (strcmp(argv[0], "help") == 0 && argc == 1) {
        print_help();
    } else if (strcmp(argv[0], "exit") == 0 && argc == 1) {
        return 1;
    } else {
        printf("Неизвестная команда, см. help\n");
    }
    return 0;
}

/* Читает signalfd. Возвращает 1, если получен сигнал завершения. */
static int handle_signal(void)
{
    struct signalfd_siginfo info;
    pid_t pid;

    if (read(signal_fd, &info, sizeof(info)) != (ssize_t)sizeof(info))
        return 0;
    if (info.ssi_signo != SIGCHLD)
        return 1;

    /* Один SIGCHLD может означать несколько завершившихся процессов. */
    while ((pid = waitpid(-1, NULL, WNOHANG)) > 0) {
        struct driver *d = find_by_pid(pid);
        if (d)
            remove_driver(d);
    }
    return 0;
}

static int init(void)
{
    sigset_t mask;

    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    sigaddset(&mask, SIGQUIT);
    sigaddset(&mask, SIGCHLD);

    /* Сигналы принимаются как обычные события через signalfd. */
    if (sigprocmask(SIG_BLOCK, &mask, &original_mask) < 0 ||
        signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signals");
        return -1;
    }

    signal_fd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    if (signal_fd < 0 || epoll_fd < 0 || watch(signal_fd) < 0) {
        perror("init");
        return -1;
    }
    return 0;
}

static void shutdown_drivers(void)
{
    size_t i;

    for (i = 0; i < driver_count; i++) {
        close(drivers[i].request_fd);
        close(drivers[i].reply_fd);
        kill(drivers[i].pid, SIGTERM);
        kill(drivers[i].pid, SIGCONT); /* на случай остановленного */
    }
    while (waitpid(-1, NULL, 0) > 0 || errno == EINTR)
        ;
    free(drivers);
}

int main(void)
{
    char input[LINE_SIZE];
    size_t length = 0;
    int eof = 0, quit = 0, discard = 0;
    int stdin_watched = 0, need_prompt = 1;
    int status = EXIT_SUCCESS;
    const int interactive = isatty(STDIN_FILENO);

    setvbuf(stdout, NULL, _IOLBF, 0);
    if (init() < 0)
        return EXIT_FAILURE;
    if (interactive)
        print_help();

    while (!quit) {
        struct epoll_event events[MAX_EVENTS];
        char *newline;
        int want_stdin, timeout = -1;
        int i, n;

        /* Выполняем накопленные строки, пока ни одна не ждёт ответа. */
        while (!quit && current == CMD_NONE &&
               (newline = memchr(input, '\n', length)) != NULL) {
            size_t used = (size_t)(newline - input) + 1;

            *newline = '\0';
            if (discard)
                discard = 0; /* хвост слишком длинной строки */
            else
                quit = execute(input);
            length -= used;
            memmove(input, input + used, length);
            need_prompt = 1;
        }
        if (quit || (eof && current == CMD_NONE))
            break;

        /*
         * Пока ждём ответы водителей, stdin убран из epoll: так вывод команд
         * не перемешивается.
         */
        want_stdin = current == CMD_NONE;
        if (want_stdin != stdin_watched) {
            if (want_stdin) {
                if (watch(STDIN_FILENO) < 0) {
                    perror("stdin должен быть терминалом или pipe");
                    status = EXIT_FAILURE;
                    break;
                }
            } else {
                epoll_ctl(epoll_fd, EPOLL_CTL_DEL, STDIN_FILENO, NULL);
            }
            stdin_watched = want_stdin;
        }

        if (current == CMD_NONE) {
            if (interactive && need_prompt) {
                printf("> ");
                fflush(stdout);
                need_prompt = 0;
            }
        } else {
            long left = deadline - now_ms();
            timeout = left > 0 ? (int)left : 0;
        }

        n = epoll_wait(epoll_fd, events, MAX_EVENTS, timeout);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            perror("epoll_wait");
            status = EXIT_FAILURE;
            break;
        }

        for (i = 0; i < n && !quit; i++) {
            int fd = events[i].data.fd;
            size_t k;

            if (fd == signal_fd) {
                quit = handle_signal();
            } else if (fd == STDIN_FILENO) {
                ssize_t got;

                if (length == sizeof(input)) {
                    printf("Слишком длинная строка\n");
                    length = 0;
                    discard = 1;
                }
                got = read(STDIN_FILENO, input + length,
                           sizeof(input) - length);
                if (got > 0) {
                    length += (size_t)got;
                } else if (got == 0 || errno != EINTR) {
                    eof = 1;
                    /* последняя строка могла быть без '\n' */
                    if (length > 0 && length < sizeof(input))
                        input[length++] = '\n';
                }
            } else {
                for (k = 0; k < driver_count; k++) {
                    if (drivers[k].reply_fd == fd) {
                        read_reply(&drivers[k]);
                        break;
                    }
                }
            }
        }

        if (current != CMD_NONE && (pending == 0 || now_ms() >= deadline))
            finish_command();
    }

    if (interactive)
        printf("\n");
    shutdown_drivers();
    close(signal_fd);
    close(epoll_fd);
    return status;
}

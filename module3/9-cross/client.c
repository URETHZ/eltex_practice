#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define REPLY_TIMEOUT_MS 2000

struct connection {
    int fd;
    uint32_t src_ip, dst_ip;
    uint16_t src_port, dst_port;
};

/* Узнаём, с какого локального адреса ядро будет отправлять пакеты серверу. */
static int find_source_ip(uint32_t dst_ip, uint16_t dst_port, uint32_t *src_ip)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    if (fd < 0) {
        perror("socket");
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = dst_ip;
    addr.sin_port = dst_port;

    /* connect() для UDP ничего не отправляет, только выбирает маршрут. */
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &len) < 0) {
        perror("connect");
        close(fd);
        return -1;
    }

    *src_ip = addr.sin_addr.s_addr;
    close(fd);
    return 0;
}

static int send_to_server(const struct connection *c,
                          const void *data, size_t len)
{
    if (send_udp(c->fd, c->src_ip, c->src_port,
                 c->dst_ip, c->dst_port, data, len) < 0) {
        perror("sendto");
        return -1;
    }
    return 0;
}

static long now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

/* Ждёт ответ на сообщение msg. Прерывается сигналом или по таймауту. */
static void wait_reply(const struct connection *c, const sigset_t *wait_mask,
                       const char *msg, size_t msg_len)
{
    static unsigned char packet[PACKET_BUF];
    const long deadline = now_ms() + REPLY_TIMEOUT_MS;

    while (!stop_requested) {
        struct pollfd pfd = { .fd = c->fd, .events = POLLIN };
        struct timespec timeout;
        struct datagram d;
        long left = deadline - now_ms();
        ssize_t n;
        int ready;

        if (left <= 0)
            break;
        timeout.tv_sec = left / 1000;
        timeout.tv_nsec = (left % 1000) * 1000000L;

        ready = ppoll(&pfd, 1, &timeout, wait_mask);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            perror("ppoll");
            return;
        }
        if (ready == 0)
            break;

        n = recv(c->fd, packet, sizeof(packet), MSG_DONTWAIT);
        if (n < 0)
            continue;

        /* Принимаем только пакеты от нашего сервера на наш порт. */
        if (parse_udp(packet, (size_t)n, &d) < 0 ||
            d.src_ip != c->dst_ip || d.src_port != c->dst_port ||
            d.dst_port != c->src_port)
            continue;

        /* Пропускаем запоздавшие ответы на предыдущие сообщения. */
        if (d.len <= msg_len || memcmp(d.data, msg, msg_len) != 0 ||
            d.data[msg_len] != ' ')
            continue;

        printf("%.*s\n", (int)d.len, (const char *)d.data);
        fflush(stdout);
        return;
    }

    if (!stop_requested)
        fprintf(stderr, "Нет ответа от сервера\n");
}

/*
 * Читаем stdin через read(), а не fgets(): буфер stdio не виден для ppoll(),
 * и строки могли бы "застревать" в нём.
 */
static void run(const struct connection *c, const sigset_t *wait_mask)
{
    char line[MAX_MSG];
    size_t len = 0;
    int too_long = 0;
    int eof = 0;

    while (!stop_requested && !eof) {
        struct pollfd pfd = { .fd = STDIN_FILENO, .events = POLLIN };
        char chunk[512];
        ssize_t n, i;

        if (ppoll(&pfd, 1, NULL, wait_mask) < 0) {
            if (errno == EINTR)
                continue;
            perror("ppoll");
            return;
        }

        n = read(STDIN_FILENO, chunk, sizeof(chunk));
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            perror("read");
            return;
        }
        if (n == 0) { /* Ctrl+D: отправляем незавершённую строку, если есть */
            eof = 1;
            chunk[0] = '\n';
            n = (len > 0 || too_long) ? 1 : 0;
        }

        for (i = 0; i < n && !stop_requested; i++) {
            if (chunk[i] != '\n') {
                if (len < sizeof(line))
                    line[len++] = chunk[i];
                else
                    too_long = 1;
                continue;
            }

            if (too_long) {
                fprintf(stderr, "Строка длиннее %d байт, не отправлена\n",
                        MAX_MSG);
            } else if (len == 5 && memcmp(line, "/quit", 5) == 0) {
                return;
            } else if (len > 0 && line[0] != '\0') {
                if (send_to_server(c, line, len) == 0)
                    wait_reply(c, wait_mask, line, len);
            }
            len = 0;
            too_long = 0;
        }
    }
}

int main(int argc, char **argv)
{
    struct connection c;
    struct in_addr server;
    sigset_t wait_mask;
    int port_fd;

    memset(&c, 0, sizeof(c));

    if (argc < 3 || argc > 4 ||
        inet_pton(AF_INET, argv[1], &server) != 1 ||
        parse_port(argv[2], &c.dst_port) < 0 ||
        (argc == 4 && parse_port(argv[3], &c.src_port) < 0)) {
        fprintf(stderr,
                "Использование: %s <IP сервера> <порт сервера> [порт клиента]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
    c.dst_ip = server.s_addr;

    if (find_source_ip(c.dst_ip, c.dst_port, &c.src_ip) < 0)
        return EXIT_FAILURE;

    if (setup_signals(&wait_mask) < 0)
        return EXIT_FAILURE;

    c.fd = open_raw_socket();
    if (c.fd < 0)
        return EXIT_FAILURE;

    port_fd = reserve_port(&c.src_port);
    if (port_fd < 0) {
        close(c.fd);
        return EXIT_FAILURE;
    }

    fprintf(stderr, "Клиент на порту %u. Введите сообщение "
            "(/quit или Ctrl+D - выход)\n", ntohs(c.src_port));

    run(&c, &wait_mask);

    /* Единая точка выхода: сюда попадаем и по /quit, и по EOF, и по сигналу. */
    send_to_server(&c, CLOSE_MSG, CLOSE_MSG_LEN);

    close(port_fd);
    close(c.fd);
    return EXIT_SUCCESS;
}

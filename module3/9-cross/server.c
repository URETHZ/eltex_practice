#include "client_table.h"
#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void handle_datagram(int fd, struct client_table *table,
                            const struct datagram *d)
{
    char ip[INET_ADDRSTRLEN];
    char reply[MAX_REPLY];
    uint64_t number;
    int suffix;

    inet_ntop(AF_INET, &d->src_ip, ip, sizeof(ip));

    if (d->len == CLOSE_MSG_LEN &&
        memcmp(d->data, CLOSE_MSG, CLOSE_MSG_LEN) == 0) {
        if (table_remove(table, d->src_ip, d->src_port))
            printf("%s:%u отключился, счётчик сброшен\n",
                   ip, ntohs(d->src_port));
        return;
    }

    if (d->len > MAX_MSG) {
        fprintf(stderr, "%s:%u: слишком длинное сообщение (%zu байт)\n",
                ip, ntohs(d->src_port), d->len);
        return;
    }

    number = table_increment(table, d->src_ip, d->src_port);
    if (number == 0) {
        fprintf(stderr, "Не хватает памяти для нового клиента\n");
        return;
    }

    /* memcpy, а не %s: сообщение не обязано быть строкой с нулём в конце. */
    memcpy(reply, d->data, d->len);
    suffix = snprintf(reply + d->len, sizeof(reply) - d->len,
                      " %" PRIu64, number);

    printf("%s:%u: \"%.*s\" (№%" PRIu64 ")\n", ip, ntohs(d->src_port),
           (int)d->len, (const char *)d->data, number);

    /* Отвечаем с того адреса, на который пришёл запрос. */
    if (send_udp(fd, d->dst_ip, d->dst_port, d->src_ip, d->src_port,
                 reply, d->len + (size_t)suffix) < 0)
        perror("sendto");
}

int main(int argc, char **argv)
{
    static unsigned char packet[PACKET_BUF];
    struct client_table table;
    sigset_t wait_mask;
    uint16_t port;
    int raw_fd, port_fd;
    int status = EXIT_SUCCESS;

    if (argc != 2 || parse_port(argv[1], &port) < 0) {
        fprintf(stderr, "Использование: %s <порт>\n", argv[0]);
        return EXIT_FAILURE;
    }

    setvbuf(stdout, NULL, _IOLBF, 0);

    if (setup_signals(&wait_mask) < 0)
        return EXIT_FAILURE;

    raw_fd = open_raw_socket();
    if (raw_fd < 0)
        return EXIT_FAILURE;

    port_fd = reserve_port(&port);
    if (port_fd < 0) {
        close(raw_fd);
        return EXIT_FAILURE;
    }

    if (table_init(&table) < 0) {
        perror("calloc");
        close(port_fd);
        close(raw_fd);
        return EXIT_FAILURE;
    }

    printf("Сервер слушает UDP-порт %u\n", ntohs(port));

    while (!stop_requested) {
        struct pollfd pfd = { .fd = raw_fd, .events = POLLIN };
        struct datagram d;
        ssize_t n;

        if (ppoll(&pfd, 1, NULL, &wait_mask) < 0) {
            if (errno == EINTR)
                continue;
            perror("ppoll");
            status = EXIT_FAILURE;
            break;
        }

        n = recv(raw_fd, packet, sizeof(packet), MSG_DONTWAIT);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            perror("recv");
            status = EXIT_FAILURE;
            break;
        }

        /* Raw-сокет получает все UDP-пакеты хоста: отбираем свой порт. */
        if (parse_udp(packet, (size_t)n, &d) == 0 && d.dst_port == port)
            handle_datagram(raw_fd, &table, &d);
    }

    printf("Сервер завершает работу\n");
    table_free(&table);
    close(port_fd);
    close(raw_fd);
    return status;
}

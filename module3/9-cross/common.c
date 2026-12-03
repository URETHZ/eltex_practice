#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

volatile sig_atomic_t stop_requested = 0;

static void on_signal(int signo)
{
    (void)signo;
    stop_requested = 1;
}

int setup_signals(sigset_t *wait_mask)
{
    static const int signals[] = { SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGPIPE };
    const size_t count = sizeof(signals) / sizeof(signals[0]);
    struct sigaction sa;
    sigset_t block;
    size_t i;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigemptyset(&block);

    for (i = 0; i < count; i++) {
        if (sigaction(signals[i], &sa, NULL) < 0) {
            perror("sigaction");
            return -1;
        }
        sigaddset(&block, signals[i]);
    }

    if (sigprocmask(SIG_BLOCK, &block, wait_mask) < 0) {
        perror("sigprocmask");
        return -1;
    }
    /* Даже если сигналы были заблокированы родителем, ждём их в ppoll. */
    for (i = 0; i < count; i++)
        sigdelset(wait_mask, signals[i]);

    return 0;
}

int open_raw_socket(void)
{
    int one = 1;
    int fd = socket(AF_INET, SOCK_RAW, IPPROTO_UDP);

    if (fd < 0) {
        perror("socket(SOCK_RAW)");
        if (errno == EPERM)
            fprintf(stderr, "Нужны права root или CAP_NET_RAW.\n");
        return -1;
    }
    if (setsockopt(fd, IPPROTO_IP, IP_HDRINCL, &one, sizeof(one)) < 0) {
        perror("setsockopt(IP_HDRINCL)");
        close(fd);
        return -1;
    }
    return fd;
}

int reserve_port(uint16_t *port)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    int fd = socket(AF_INET, SOCK_DGRAM, 0);

    if (fd < 0) {
        perror("socket(SOCK_DGRAM)");
        return -1;
    }

    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = *port;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 ||
        getsockname(fd, (struct sockaddr *)&addr, &len) < 0) {
        perror("bind");
        close(fd);
        return -1;
    }

    *port = addr.sin_port;
    /* Из этого сокета не читаем: после заполнения буфера ядро всё отбросит. */
    return fd;
}

/* Сумма 16-битных слов для контрольной суммы (RFC 1071). */
static uint32_t sum_words(const void *data, size_t len, uint32_t sum)
{
    const unsigned char *p = data;

    while (len > 1) {
        uint16_t word;
        memcpy(&word, p, sizeof(word));
        sum += word;
        p += 2;
        len -= 2;
    }
    if (len == 1) {
        uint16_t word = 0;
        memcpy(&word, p, 1);
        sum += word;
    }
    return sum;
}

/* Контрольная сумма UDP считается вместе с псевдозаголовком IP. */
static uint16_t udp_checksum(uint32_t src_ip, uint32_t dst_ip,
                             const unsigned char *udp, size_t udp_len)
{
    struct {
        uint32_t src;
        uint32_t dst;
        uint8_t zero;
        uint8_t protocol;
        uint16_t length;
    } pseudo = { src_ip, dst_ip, 0, IPPROTO_UDP, htons((uint16_t)udp_len) };
    uint32_t sum = 0;
    uint16_t result;

    sum = sum_words(&pseudo, sizeof(pseudo), sum);
    sum = sum_words(udp, udp_len, sum);
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    result = (uint16_t)~sum;
    /* Ноль в UDP означает "суммы нет", поэтому передаём 0xFFFF. */
    return result ? result : 0xFFFF;
}

int send_udp(int fd, uint32_t src_ip, uint16_t src_port,
             uint32_t dst_ip, uint16_t dst_port,
             const void *data, size_t len)
{
    unsigned char packet[sizeof(struct iphdr) + sizeof(struct udphdr) + MAX_REPLY];
    struct iphdr ip;
    struct udphdr udp;
    struct sockaddr_in dst;
    const size_t udp_len = sizeof(udp) + len;
    const size_t total = sizeof(ip) + udp_len;

    if (len > MAX_REPLY) {
        errno = EMSGSIZE;
        return -1;
    }

    memset(&ip, 0, sizeof(ip));
    ip.version = 4;
    ip.ihl = sizeof(ip) / 4;
    ip.tot_len = htons((uint16_t)total);
    ip.ttl = 64;
    ip.protocol = IPPROTO_UDP;
    ip.saddr = src_ip;
    ip.daddr = dst_ip;
    /* id и контрольную сумму IP при IP_HDRINCL заполняет ядро. */

    memset(&udp, 0, sizeof(udp));
    udp.source = src_port;
    udp.dest = dst_port;
    udp.len = htons((uint16_t)udp_len);

    memcpy(packet, &ip, sizeof(ip));
    memcpy(packet + sizeof(ip), &udp, sizeof(udp));
    memcpy(packet + sizeof(ip) + sizeof(udp), data, len);

    udp.check = udp_checksum(src_ip, dst_ip, packet + sizeof(ip), udp_len);
    memcpy(packet + sizeof(ip), &udp, sizeof(udp));

    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = dst_ip;

    if (sendto(fd, packet, total, 0, (struct sockaddr *)&dst, sizeof(dst)) < 0)
        return -1;
    return 0;
}

int parse_udp(const unsigned char *packet, size_t size, struct datagram *out)
{
    struct iphdr ip;
    struct udphdr udp;
    size_t ip_len, udp_len;

    if (size < sizeof(ip))
        return -1;
    memcpy(&ip, packet, sizeof(ip));

    ip_len = (size_t)ip.ihl * 4;
    if (ip.version != 4 || ip.protocol != IPPROTO_UDP ||
        ip_len < sizeof(ip) || size < ip_len + sizeof(udp))
        return -1;
    memcpy(&udp, packet + ip_len, sizeof(udp));

    udp_len = ntohs(udp.len);
    if (udp_len < sizeof(udp) || udp_len > size - ip_len)
        return -1;

    out->src_ip = ip.saddr;
    out->dst_ip = ip.daddr;
    out->src_port = udp.source;
    out->dst_port = udp.dest;
    out->data = packet + ip_len + sizeof(udp);
    out->len = udp_len - sizeof(udp);
    return 0;
}

int parse_port(const char *text, uint16_t *port)
{
    char *end;
    long value;

    errno = 0;
    value = strtol(text, &end, 10);
    if (errno || end == text || *end != '\0' || value < 1 || value > 65535)
        return -1;

    *port = htons((uint16_t)value);
    return 0;
}

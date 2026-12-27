// SPDX-License-Identifier: GPL-2.0-only
#include <errno.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "protocol.h"

int main(int argc, char **argv)
{
    const char *message = argc > 1 ? argv[1] : "Hello from userspace!";
    const size_t length = strlen(message);
    const unsigned int seq = 1;
    struct sockaddr_nl local = { .nl_family = AF_NETLINK };
    struct sockaddr_nl kernel = { .nl_family = AF_NETLINK, .nl_pid = 0 };
    struct sockaddr_nl peer = {0};
    struct timeval timeout = { .tv_sec = 3 };
    union {
        struct nlmsghdr header;
        unsigned char bytes[NLMSG_SPACE(LAB_REPLY_MAX)];
    } tx = {0}, rx = {0};
    struct nlmsghdr *request = &tx.header, *reply = &rx.header;
    struct iovec iov = { .iov_base = rx.bytes, .iov_len = sizeof(rx.bytes) };
    struct msghdr response = {
        .msg_name = &peer,
        .msg_namelen = sizeof(peer),
        .msg_iov = &iov,
        .msg_iovlen = 1,
    };
    ssize_t n;
    int fd, result = EXIT_FAILURE;

    if (!length || length > LAB_MAX_PAYLOAD) {
        fprintf(stderr, "Message must contain 1..%d bytes\n", LAB_MAX_PAYLOAD);
        return EXIT_FAILURE;
    }

    fd = socket(AF_NETLINK, SOCK_RAW, LAB_NETLINK_PROTOCOL);
    if (fd < 0) {
        perror("socket (is the module loaded?)");
        return EXIT_FAILURE;
    }
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        perror("bind");
        goto done;
    }
    /* Ограничиваем время ожидания ответа. */
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
        perror("setsockopt");
        goto done;
    }

    request->nlmsg_len = NLMSG_LENGTH(length);
    request->nlmsg_type = LAB_MESSAGE_TYPE;
    request->nlmsg_flags = NLM_F_REQUEST;
    request->nlmsg_seq = seq;
    memcpy(NLMSG_DATA(request), message, length);

    printf("Sending: %s\n", message);
    n = sendto(fd, tx.bytes, request->nlmsg_len, 0,
               (struct sockaddr *)&kernel, sizeof(kernel));
    if (n < 0) {
        perror("sendto");
        goto done;
    }
    if ((size_t)n != request->nlmsg_len) {
        fprintf(stderr, "Incomplete send\n");
        goto done;
    }

    n = recvmsg(fd, &response, 0);
    if (n < 0) {
        perror("recvmsg");
        goto done;
    }
    /* Проверяем отправителя и заголовок ответа. */
    if ((response.msg_flags & MSG_TRUNC) || peer.nl_pid != 0 ||
        peer.nl_family != AF_NETLINK ||
        !NLMSG_OK(reply, n) || reply->nlmsg_type != LAB_MESSAGE_TYPE ||
        reply->nlmsg_seq != seq) {
        fprintf(stderr, "Invalid or unexpected Netlink reply\n");
        goto done;
    }

    const size_t payload = NLMSG_PAYLOAD(reply, 0);
    const size_t prefix = sizeof(LAB_REPLY_PREFIX) - 1;
    if (payload != prefix + length ||
        memcmp(NLMSG_DATA(reply), LAB_REPLY_PREFIX, prefix) ||
        memcmp((char *)NLMSG_DATA(reply) + prefix, message, length)) {
        fprintf(stderr, "Reply payload does not match request\n");
        goto done;
    }
    printf("Received: %.*s\n", (int)payload, (char *)NLMSG_DATA(reply));
    result = EXIT_SUCCESS;
done:
    close(fd);
    return result;
}

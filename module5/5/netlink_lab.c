// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/skbuff.h>
#include <linux/netlink.h>
#include <net/netlink.h>
#include <net/net_namespace.h>
#include <net/sock.h>
#include "protocol.h"

static struct sock *nl_socket;

static void lab_receive(struct sk_buff *skb)
{
    const struct nlmsghdr *request;
    struct nlmsghdr *reply;
    struct sk_buff *out;
    struct sock *socket;
    int length, ret;
    size_t prefix_len = sizeof(LAB_REPLY_PREFIX) - 1;
    /* Берём реальный ID сокета отправителя. */
    u32 portid = NETLINK_CB(skb).portid;

    /* Проверяем заголовок и длину сообщения. */
    if (skb->len < NLMSG_HDRLEN)
        return;
    request = nlmsg_hdr(skb);
    if (!nlmsg_ok(request, skb->len) ||
        request->nlmsg_type != LAB_MESSAGE_TYPE || !portid)
        return;

    length = nlmsg_len(request);
    if (length < 1 || length > LAB_MAX_PAYLOAD)
        return;

    socket = READ_ONCE(nl_socket);
    if (!socket)
        return;

    pr_info_ratelimited("netlink_lab: received %d bytes from port %u\n",
                        length, portid);
    out = nlmsg_new(prefix_len + length, GFP_ATOMIC);
    if (!out)
        return;
    reply = nlmsg_put(out, 0, request->nlmsg_seq, LAB_MESSAGE_TYPE,
                      prefix_len + length, 0);
    if (!reply) {
        nlmsg_free(out);
        return;
    }
    /* Формируем ответ из префикса и входного текста. */
    memcpy(nlmsg_data(reply), LAB_REPLY_PREFIX, prefix_len);
    memcpy((char *)nlmsg_data(reply) + prefix_len, nlmsg_data(request), length);

    ret = nlmsg_unicast(socket, out, portid);
    if (ret < 0)
        pr_warn_ratelimited("netlink_lab: send failed: %d\n", ret);
}

static int __init lab_init(void)
{
    struct netlink_kernel_cfg cfg = {
        .input = lab_receive,
    };

    nl_socket = netlink_kernel_create(&init_net, LAB_NETLINK_PROTOCOL, &cfg);
    if (!nl_socket) {
        pr_err("netlink_lab: protocol %d unavailable\n", LAB_NETLINK_PROTOCOL);
        return -EADDRINUSE;
    }
    pr_info("netlink_lab: protocol %d ready\n", LAB_NETLINK_PROTOCOL);
    return 0;
}

static void __exit lab_exit(void)
{
    netlink_kernel_release(nl_socket);
    pr_info("netlink_lab: unloaded\n");
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("Bounded request/reply communication using raw Netlink");

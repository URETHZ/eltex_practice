// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/proc_fs.h>
#include <linux/fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/spinlock.h>
#include <linux/inet.h>
#include <linux/ip.h>
#include <linux/skbuff.h>
#include <linux/netfilter.h>
#include <linux/netfilter_ipv4.h>
#include <linux/version.h>
#include <net/net_namespace.h>

#define PROC_NAME "lab6_blocklist"
#define MAX_ADDRESSES 32
#define COMMAND_SIZE 64

static __be32 addresses[MAX_ADDRESSES];
static unsigned int used;
static DEFINE_SPINLOCK(list_lock);
static struct proc_dir_entry *entry;

static unsigned int block_destination(void *priv, struct sk_buff *skb,
                                      const struct nf_hook_state *state)
{
    struct iphdr header;
    const struct iphdr *ip;
    unsigned int i;
    bool blocked = false;

    ip = skb_header_pointer(skb, skb_network_offset(skb), sizeof(header), &header);
    if (!ip || ip->version != 4)
        return NF_ACCEPT;

    /* Проверяем адрес назначения в чёрном списке. */
    spin_lock_bh(&list_lock);
    for (i = 0; i < used; ++i) {
        if (addresses[i] == ip->daddr) {
            blocked = true;
            break;
        }
    }
    spin_unlock_bh(&list_lock);
    return blocked ? NF_DROP : NF_ACCEPT;
}

static struct nf_hook_ops hook = {
    .hook = block_destination,
    .pf = NFPROTO_IPV4,
    .hooknum = NF_INET_LOCAL_OUT,
    .priority = NF_IP_PRI_FILTER,
};

static int list_show(struct seq_file *seq, void *unused)
{
    __be32 snapshot[MAX_ADDRESSES];
    unsigned int n, i;

    /* Копируем список, чтобы не держать блокировку при выводе. */
    spin_lock_bh(&list_lock);
    n = used;
    memcpy(snapshot, addresses, n * sizeof(snapshot[0]));
    spin_unlock_bh(&list_lock);

    for (i = 0; i < n; ++i)
        seq_printf(seq, "%pI4\n", &snapshot[i]);
    return 0;
}

static int list_open(struct inode *inode, struct file *file)
{
    return single_open(file, list_show, NULL);
}

static ssize_t list_write(struct file *file, const char __user *buf,
                          size_t count, loff_t *pos)
{
    char tmp[COMMAND_SIZE];
    char *command, *arg;
    const char *end;
    __be32 address;
    unsigned int i;
    bool add;
    int ret = 0;

    if (!count)
        return 0;
    if (count >= sizeof(tmp))
        return -EMSGSIZE;
    if (copy_from_user(tmp, buf, count))
        return -EFAULT;
    if (memchr(tmp, '\0', count))
        return -EINVAL;
    tmp[count] = '\0';
    command = strim(tmp);
    if (!strcmp(command, "clear")) {
        spin_lock_bh(&list_lock);
        used = 0;
        spin_unlock_bh(&list_lock);
        return count;
    }
    if (!strncmp(command, "add ", 4))
        add = true;
    else if (!strncmp(command, "del ", 4))
        add = false;
    else
        return -EINVAL;

    /* Проверяем формат IPv4-адреса. */
    arg = strim(command + 4);
    if (!in4_pton(arg, -1, (u8 *)&address, -1, &end) || *end)
        return -EINVAL;

    spin_lock_bh(&list_lock);
    for (i = 0; i < used; ++i)
        if (addresses[i] == address)
            break;

    if (add) {
        if (i < used)
            ret = -EEXIST;
        else if (used == MAX_ADDRESSES)
            ret = -ENOSPC;
        else
            addresses[used++] = address;
    } else {
        if (i == used)
            ret = -ENOENT;
        else
            addresses[i] = addresses[--used];
    }
    spin_unlock_bh(&list_lock);

    if (ret)
        return ret;
    return count;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 6, 0)
static const struct proc_ops list_ops = {
    .proc_open = list_open,
    .proc_read = seq_read,
    .proc_write = list_write,
    .proc_lseek = seq_lseek,
    .proc_release = single_release,
};
#else
static const struct file_operations list_ops = {
    .owner = THIS_MODULE,
    .open = list_open,
    .read = seq_read,
    .write = list_write,
    .llseek = seq_lseek,
    .release = single_release,
};
#endif

static int __init lab_init(void)
{
    int ret;

    ret = nf_register_net_hook(&init_net, &hook);
    if (ret)
        return ret;
    entry = proc_create(PROC_NAME, 0600, NULL, &list_ops);
    if (!entry) {
        nf_unregister_net_hook(&init_net, &hook);
        return -ENOMEM;
    }

    pr_info("filter_lab: IPv4 LOCAL_OUT filtering; /proc/%s\n", PROC_NAME);
    return 0;
}

static void __exit lab_exit(void)
{
    proc_remove(entry);
    nf_unregister_net_hook(&init_net, &hook);
    pr_info("filter_lab: unloaded\n");
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("Filter outgoing IPv4 destinations using a procfs blocklist");

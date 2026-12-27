// SPDX-License-Identifier: GPL-2.0-only
#include <linux/module.h>
#include <linux/string.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/version.h>

#define PROC_NAME "lab2_message"
#define BUFFER_SIZE 256
#define PROC_MODE 0644

static char message[BUFFER_SIZE] = "Hello from procfs!\n";
static size_t message_len = sizeof("Hello from procfs!\n") - 1;
static DEFINE_MUTEX(message_lock);
static struct proc_dir_entry *entry;

/* Учитываем смещение и конец файла. */
static ssize_t lab_read(struct file *file, char __user *buf,
                        size_t count, loff_t *pos)
{
    ssize_t ret;

    mutex_lock(&message_lock);
    ret = simple_read_from_buffer(buf, count, pos, message, message_len);
    mutex_unlock(&message_lock);
    return ret;
}

static ssize_t lab_write(struct file *file, const char __user *buf,
                         size_t count, loff_t *pos)
{
    char tmp[BUFFER_SIZE];

    if (!count)
        return 0;
    /* Проверяем размер, чтобы не переполнить буфер. */
    if (count >= sizeof(tmp))
        return -EMSGSIZE;
    if (copy_from_user(tmp, buf, count))
        return -EFAULT;
    tmp[count] = '\0';

    /* Защищаем общий буфер при записи. */
    mutex_lock(&message_lock);
    memcpy(message, tmp, count + 1);
    message_len = count;
    mutex_unlock(&message_lock);

    *pos = 0;
    return count;
}

/* Выбираем обработчики по версии ядра. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 6, 0)
static const struct proc_ops lab_ops = {
    .proc_read = lab_read,
    .proc_write = lab_write,
};
#else
static const struct file_operations lab_ops = {
    .owner = THIS_MODULE,
    .read = lab_read,
    .write = lab_write,
};
#endif

static int __init lab_init(void)
{
    entry = proc_create(PROC_NAME, PROC_MODE, NULL, &lab_ops);
    if (!entry)
        return -ENOMEM;

    pr_info("proc_lab: created /proc/%s\n", PROC_NAME);
    return 0;
}

static void __exit lab_exit(void)
{
    proc_remove(entry);
    pr_info("proc_lab: removed /proc/%s\n", PROC_NAME);
}
module_init(lab_init);
module_exit(lab_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("Read/write message through procfs");

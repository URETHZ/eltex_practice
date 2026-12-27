// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/mutex.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/err.h>

#define DEVICE_NAME "lab4_chardev"
#define BUFFER_SIZE 256

static int major;
static struct class *lab_class;
static char message[BUFFER_SIZE] = "Hello from char device!\n";
static size_t message_len = sizeof("Hello from char device!\n") - 1;
static DEFINE_MUTEX(message_lock);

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
    /* Ограничиваем размер записи. */
    if (count >= sizeof(tmp))
        return -EMSGSIZE;
    if (copy_from_user(tmp, buf, count))
        return -EFAULT;
    tmp[count] = '\0';

    /* Сохраняем полученное сообщение. */
    mutex_lock(&message_lock);
    memcpy(message, tmp, count + 1);
    message_len = count;
    mutex_unlock(&message_lock);

    *pos = 0;
    return count;
}

static int lab_open(struct inode *inode, struct file *file)
{
    if (iminor(inode) != 0)
        return -ENODEV;
    return nonseekable_open(inode, file);
}

static const struct file_operations lab_fops = {
    .owner = THIS_MODULE,
    .open = lab_open,
    .read = lab_read,
    .write = lab_write,
};

static int __init lab_init(void)
{
    struct device *dev;
    int ret;

    major = register_chrdev(0, DEVICE_NAME, &lab_fops);
    if (major < 0)
        return major;

/* Сигнатура class_create зависит от версии ядра. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    lab_class = class_create(DEVICE_NAME);
#else
    lab_class = class_create(THIS_MODULE, DEVICE_NAME);
#endif
    if (IS_ERR(lab_class)) {
        ret = PTR_ERR(lab_class);
        goto unregister;
    }

    dev = device_create(lab_class, NULL, MKDEV(major, 0), NULL, DEVICE_NAME);
    if (IS_ERR(dev)) {
        ret = PTR_ERR(dev);
        goto destroy_class;
    }
    pr_info("chardev_lab: major=%d, device=/dev/%s\n", major, DEVICE_NAME);
    return 0;

/* При ошибке освобождаем созданные ресурсы. */
destroy_class:
    class_destroy(lab_class);
unregister:
    unregister_chrdev(major, DEVICE_NAME);
    return ret;
}

static void __exit lab_exit(void)
{
    device_destroy(lab_class, MKDEV(major, 0));
    class_destroy(lab_class);
    unregister_chrdev(major, DEVICE_NAME);
    pr_info("chardev_lab: unloaded\n");
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("Character device with read/write methods");

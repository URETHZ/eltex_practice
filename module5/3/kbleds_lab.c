// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/tty.h>
#include <linux/tty_driver.h>
#include <linux/tty_port.h>
#include <linux/kd.h>
#include <linux/vt_kern.h>
#include <linux/console_struct.h>
#include <linux/console.h>
#include <linux/workqueue.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>

#define ALL_LEDS 0x07
#define RESTORE_LEDS 0xff
#define BLINK_MS 400

static struct tty_struct *led_tty;
static struct kobject *led_kobj;
static unsigned int mask;
static bool phase;
/* -1: ioctl ещё не выполнен успешно. */
static int applied = -1;
static DEFINE_MUTEX(led_lock);

static int set_leds(unsigned int value)
{
    int ret = led_tty->ops->ioctl(led_tty, KDSETLED, value);

    if (!ret)
        applied = value;
    return ret;
}

static void blink_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(blink_work, blink_work_fn);

static void blink_work_fn(struct work_struct *work)
{
    int ret;

    mutex_lock(&led_lock);
    if (mask) {
        phase = !phase;
        ret = set_leds(phase ? mask : 0);
        if (ret)
            pr_warn_ratelimited("kbleds_lab: KDSETLED returned %d\n", ret);
        schedule_delayed_work(&blink_work, msecs_to_jiffies(BLINK_MS));
    }
    mutex_unlock(&led_lock);
}

static ssize_t mask_show(struct kobject *kobj,
                         struct kobj_attribute *attr, char *buf)
{
    unsigned int value;

    mutex_lock(&led_lock);
    value = mask;
    mutex_unlock(&led_lock);
    return sprintf(buf, "%u\n", value);
}

static ssize_t mask_store(struct kobject *kobj,
                          struct kobj_attribute *attr,
                          const char *buf, size_t count)
{
    unsigned int value;
    int ret;

    ret = kstrtouint(buf, 10, &value);
    if (ret)
        return ret;
    if (value > ALL_LEDS)
        return -EINVAL;

    mutex_lock(&led_lock);
    ret = set_leds(value ? value : RESTORE_LEDS);
    if (!ret) {
        mask = value;
        phase = !!value;
        if (mask)
            mod_delayed_work(system_wq, &blink_work,
                             msecs_to_jiffies(BLINK_MS));
        /* Маска 0 останавливает мигание. */
    }
    mutex_unlock(&led_lock);

    if (ret)
        return ret;
    return count;
}

static ssize_t applied_show(struct kobject *kobj,
                            struct kobj_attribute *attr, char *buf)
{
    int value;

    mutex_lock(&led_lock);
    value = applied;
    mutex_unlock(&led_lock);
    return sprintf(buf, "%d\n", value);
}

static struct kobj_attribute mask_attr = __ATTR(mask, 0644, mask_show, mask_store);
static struct kobj_attribute applied_attr = __ATTR_RO(applied);

static struct attribute *led_attrs[] = {
    &mask_attr.attr,
    &applied_attr.attr,
    NULL,
};

static const struct attribute_group led_group = {
    .attrs = led_attrs,
};

static int __init lab_init(void)
{
    int ret;
    struct vc_data *vc;

    /* Сохраняем ссылку на активную консоль. */
    console_lock();
    vc = vc_cons[fg_console].d;
    if (vc)
        led_tty = tty_port_tty_get(&vc->port);
    console_unlock();

    if (!led_tty)
        return -ENODEV;
    if (!led_tty->ops || !led_tty->ops->ioctl) {
        ret = -ENODEV;
        goto put_tty;
    }

    led_kobj = kobject_create_and_add("lab3_leds", kernel_kobj);
    if (!led_kobj) {
        ret = -ENOMEM;
        goto put_tty;
    }
    ret = sysfs_create_group(led_kobj, &led_group);
    if (ret)
        goto put_kobj;

    pr_info("kbleds_lab: /sys/kernel/lab3_leds/mask (tty %s)\n",
            led_tty->name);
    return 0;

put_kobj:
    kobject_put(led_kobj);
put_tty:
    tty_kref_put(led_tty);
    return ret;
}

static void __exit lab_exit(void)
{
    int ret;

    sysfs_remove_group(led_kobj, &led_group);
    kobject_put(led_kobj);

    mutex_lock(&led_lock);
    mask = 0;
    mutex_unlock(&led_lock);

    /* Дожидаемся завершения отложенной работы. */
    cancel_delayed_work_sync(&blink_work);
    ret = set_leds(RESTORE_LEDS);
    if (ret)
        pr_warn("kbleds_lab: restore failed: %d\n", ret);
    tty_kref_put(led_tty);
    pr_info("kbleds_lab: unloaded\n");
}

module_init(lab_init);
module_exit(lab_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("Blink LEDs via KDSETLED ioctl, controlled by sysfs");

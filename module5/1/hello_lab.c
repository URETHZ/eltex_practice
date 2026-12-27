// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/module.h>
#include <linux/printk.h>

static int __init hello_init(void)
{
    pr_info("hello_lab: Hello, World!\n");
    return 0;
}

static void __exit hello_exit(void)
{
    pr_info("hello_lab: Goodbye, World!\n");
}

module_init(hello_init);
module_exit(hello_exit);

MODULE_AUTHOR("Береснев Юрий");
MODULE_DESCRIPTION("My first Linux kernel module: greetings on load and unload");
MODULE_LICENSE("GPL");
/* Учебное название лицензии. */
MODULE_INFO(lab_license, "Study Module License 1.0");
MODULE_VERSION("1.0");

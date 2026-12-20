// SPDX-License-Identifier: GPL-2.0
/* Lab 5: hai bộ đệm độc lập. Chưa đồng bộ truy cập đồng thời.
 * Ghi theo vị trí, không cắt phần đuôi. Seek trong [0, data_size].
 */
#include <linux/module.h>
#include <linux/version.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/uaccess.h>
#include <linux/errno.h>
#include <linux/string.h>

#define DEVICE_NAME "simplebuf"
#define NUM_DEVICES 2
#define BUFFER_SIZE 128

static int trace;
module_param(trace, int, 0444);
MODULE_PARM_DESC(trace, "log open, release, read and write: 0 = off, 1 = on");

struct simplebuf_device {
    struct cdev cdev;
    dev_t devt;
    char buffer[BUFFER_SIZE];
    size_t data_size;
};

static dev_t base_devt;
static struct simplebuf_device sbdevs[NUM_DEVICES];
static struct class *sbclass;

static int simplebuf_open(struct inode *inode, struct file *filp)
{
    struct simplebuf_device *dev;

    /* Lấy đúng struct simplebuf_device tương ứng với minor được mở */
    dev = container_of(inode->i_cdev, struct simplebuf_device, cdev);
    filp->private_data = dev;
    if (trace)
        pr_info("simplebuf: open, minor=%u\n", iminor(inode));
    return 0;
}

static int simplebuf_release(struct inode *inode, struct file *filp)
{
    if (trace)
        pr_info("simplebuf: release, minor=%u\n", iminor(inode));
    return 0;
}

static ssize_t simplebuf_read(struct file *filp, char __user *buf,
                              size_t count, loff_t *ppos)
{
    struct simplebuf_device *dev = filp->private_data;
    size_t available, not_copied, copied;

    if (count == 0)
        return 0;

    if (*ppos < 0 || *ppos > (loff_t)BUFFER_SIZE)
        return -EINVAL;

    if (*ppos >= (loff_t)dev->data_size)
        return 0; /* EOF */

    available = dev->data_size - (size_t)*ppos;
    if (count > available)
        count = available;

    not_copied = copy_to_user(buf, dev->buffer + (size_t)*ppos, count);
    copied = count - not_copied;
    if (copied == 0)
        return -EFAULT;

    *ppos += copied;
    if (trace)
        pr_info("simplebuf: read, minor=%u, bytes=%zu\n",
                MINOR(dev->devt), copied);
    return copied;
}

static ssize_t simplebuf_write(struct file *filp, const char __user *buf,
                               size_t count, loff_t *ppos)
{
    struct simplebuf_device *dev = filp->private_data;
    char tmp[BUFFER_SIZE];
    size_t available, not_copied, copied;

    if (count == 0)
        return 0;

    if (*ppos < 0 || *ppos > (loff_t)BUFFER_SIZE)
        return -EINVAL;

    if (*ppos == (loff_t)BUFFER_SIZE)
        return -ENOSPC;

    available = BUFFER_SIZE - (size_t)*ppos;
    if (count > available)
        count = available;

    not_copied = copy_from_user(tmp, buf, count);
    copied = count - not_copied;
    if (copied == 0)
        return -EFAULT;

    /* Chỉ cập nhật các byte đã sao chép được, giữ nguyên phần còn lại. */
    memcpy(dev->buffer + (size_t)*ppos, tmp, copied);
    *ppos += copied;
    if (*ppos > (loff_t)dev->data_size)
        dev->data_size = (size_t)*ppos;

    if (trace)
        pr_info("simplebuf: write, minor=%u, bytes=%zu\n",
                MINOR(dev->devt), copied);
    return copied;
}

static loff_t simplebuf_llseek(struct file *filp, loff_t offset, int whence)
{
    struct simplebuf_device *dev = filp->private_data;
    loff_t base, new_pos;

    switch (whence) {
    case SEEK_SET:
        base = 0;
        break;
    case SEEK_CUR:
        base = filp->f_pos;
        break;
    case SEEK_END:
        base = (loff_t)dev->data_size;
        break;
    default:
        return -EINVAL;
    }

    if (offset < -base || offset > (loff_t)dev->data_size - base)
        return -EINVAL;

    new_pos = base + offset;
    filp->f_pos = new_pos;
    return new_pos;
}

static const struct file_operations simplebuf_fops = {
    .owner   = THIS_MODULE,
    .open    = simplebuf_open,
    .release = simplebuf_release,
    .read    = simplebuf_read,
    .write   = simplebuf_write,
    .llseek  = simplebuf_llseek,
};

static int __init simplebuf_init(void)
{
    struct device *dev;
    int ret, i;

    if (trace != 0 && trace != 1) {
        pr_err("simplebuf: trace must be 0 or 1\n");
        return -EINVAL;
    }

    /* 1. Cấp phát dải 2 số hiệu liên tiếp */
    ret = alloc_chrdev_region(&base_devt, 0, NUM_DEVICES, DEVICE_NAME);
    if (ret < 0)
        return ret;

    /* 2. Tạo class theo phiên bản kernel. */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    sbclass = class_create(DEVICE_NAME);
#else
    sbclass = class_create(THIS_MODULE, DEVICE_NAME);
#endif
    if (IS_ERR(sbclass)) {
        ret = PTR_ERR(sbclass);
        goto err_region;
    }

    /* 3. Khởi tạo cdev và device object độc lập cho từng thiết bị */
    for (i = 0; i < NUM_DEVICES; i++) {
        sbdevs[i].devt = MKDEV(MAJOR(base_devt), MINOR(base_devt) + i);
        sbdevs[i].data_size = 0;

        cdev_init(&sbdevs[i].cdev, &simplebuf_fops);
        sbdevs[i].cdev.owner = THIS_MODULE;

        ret = cdev_add(&sbdevs[i].cdev, sbdevs[i].devt, 1);
        if (ret < 0)
            goto err_loop;

        dev = device_create(sbclass, NULL, sbdevs[i].devt, NULL,
                            "simplebuf%d", i);
        if (IS_ERR(dev)) {
            ret = PTR_ERR(dev);
            cdev_del(&sbdevs[i].cdev);
            goto err_loop;
        }
    }

    pr_info("simplebuf: registered %d independent devices (major=%u, minor=%u..%u)\n",
            NUM_DEVICES, MAJOR(base_devt),
            MINOR(base_devt), MINOR(base_devt) + NUM_DEVICES - 1);
    return 0;

err_loop:
    while (--i >= 0) {
        device_destroy(sbclass, sbdevs[i].devt);
        cdev_del(&sbdevs[i].cdev);
    }
    class_destroy(sbclass);
err_region:
    unregister_chrdev_region(base_devt, NUM_DEVICES);
    return ret;
}

static void __exit simplebuf_exit(void)
{
    int i;

    for (i = NUM_DEVICES - 1; i >= 0; i--) {
        device_destroy(sbclass, sbdevs[i].devt);
        cdev_del(&sbdevs[i].cdev);
    }

    class_destroy(sbclass);
    unregister_chrdev_region(base_devt, NUM_DEVICES);
    pr_info("simplebuf: unregistered %d independent devices\n", NUM_DEVICES);
}

module_init(simplebuf_init);
module_exit(simplebuf_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("LDD Teaching Laboratory");
MODULE_DESCRIPTION("Modern simplebuf character driver (two independent devices)");

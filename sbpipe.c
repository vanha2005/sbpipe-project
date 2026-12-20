// SPDX-License-Identifier: GPL-2.0
/* Hai stream FIFO độc lập, phát triển từ simplebuf (Lab 5). */
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>

#define DEVICE_NAME "sbpipe"
#define NUM_DEVICES 2
#define ATOMIC_BYTES 64

static unsigned int capacity = 4096;
module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "FIFO size per device in bytes (minimum 64)");

static int trace;
module_param(trace, int, 0444);
MODULE_PARM_DESC(trace, "Log open, release and successful I/O (0 or 1)");

struct sbpipe_device {
	struct cdev cdev;
	dev_t devt;
	struct mutex lock;	/* Bảo vệ dữ liệu FIFO, head, count và writers. */
	wait_queue_head_t readable, writable;
	char *buffer;
	size_t head;	/* Byte cũ nhất; đuôi = (head + count) % capacity */
	size_t count;
	unsigned int writers;
};

static dev_t base_devt;
static struct sbpipe_device sbdevs[NUM_DEVICES];
static struct class *sbclass;

static int sbpipe_open(struct inode *inode, struct file *filp)
{
	struct sbpipe_device *dev = container_of(inode->i_cdev,
						struct sbpipe_device, cdev);
	int ret;

	/* Không mở minor đầu khi minor sau còn đang khởi tạo. */
	if (module_is_coming(THIS_MODULE))
		return -ENODEV;

	ret = stream_open(inode, filp);
	if (ret)
		return ret;
	filp->private_data = dev;
	if (filp->f_mode & FMODE_WRITE) {
		mutex_lock(&dev->lock);
		WRITE_ONCE(dev->writers, dev->writers + 1);
		mutex_unlock(&dev->lock);
	}
	if (trace)
		pr_info("sbpipe: open, minor=%u\n", iminor(inode));
	return 0;
}

static int sbpipe_release(struct inode *inode, struct file *filp)
{
	struct sbpipe_device *dev = filp->private_data;

	if (filp->f_mode & FMODE_WRITE) {
		mutex_lock(&dev->lock);
		WRITE_ONCE(dev->writers, dev->writers - 1);
		mutex_unlock(&dev->lock);
		/* Đánh thức bên đọc để kiểm tra EOF khi đóng bên ghi. */
		wake_up_interruptible(&dev->readable);
	}
	if (trace)
		pr_info("sbpipe: release, minor=%u\n", iminor(inode));
	return 0;
}

static ssize_t sbpipe_read(struct file *filp, char __user *buf,
			   size_t len, loff_t *ppos)
{
	struct sbpipe_device *dev = filp->private_data;
	size_t first;
	int ret;

	if (!len)
		return 0;

	for (;;) {
		if (mutex_lock_interruptible(&dev->lock))
			return -ERESTARTSYS;
		if (dev->count)
			break;
		if (!dev->writers) {
			mutex_unlock(&dev->lock);
			return 0;
		}
		mutex_unlock(&dev->lock);
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;
		/* Kiểm tra lại dưới khóa vì luồng khác có thể đã đọc hết. */
		ret = wait_event_interruptible(dev->readable,
					       READ_ONCE(dev->count) ||
					       !READ_ONCE(dev->writers));
		if (ret)
			return ret;
	}

	len = min(len, dev->count);
	first = min(len, capacity - dev->head);
	if (copy_to_user(buf, dev->buffer + dev->head, first) ||
	    (len > first && copy_to_user(buf + first, dev->buffer, len - first))) {
		mutex_unlock(&dev->lock);
		return -EFAULT;
	}
	dev->head = (dev->head + len) % capacity;
	WRITE_ONCE(dev->count, dev->count - len);
	mutex_unlock(&dev->lock);
	wake_up_interruptible(&dev->writable);

	if (trace)
		pr_info("sbpipe: read, minor=%u, bytes=%zu\n", MINOR(dev->devt), len);
	return len;
}

static ssize_t sbpipe_write(struct file *filp, const char __user *buf,
			    size_t len, loff_t *ppos)
{
	struct sbpipe_device *dev = filp->private_data;
	/* Ghi ngắn cần đủ chỗ cho cả khối, ghi dài chỉ cần một ô. */
	size_t need = len <= ATOMIC_BYTES ? len : 1;
	size_t tail, first;
	int ret;

	if (!len)
		return 0;

	for (;;) {
		if (mutex_lock_interruptible(&dev->lock))
			return -ERESTARTSYS;
		if (capacity - dev->count >= need)
			break;
		mutex_unlock(&dev->lock);
		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;
		ret = wait_event_interruptible(dev->writable,
					       capacity - READ_ONCE(dev->count) >= need);
		if (ret)
			return ret;
	}

	len = min(len, capacity - dev->count);
	tail = (dev->head + dev->count) % capacity;
	first = min(len, capacity - tail);

	/*
	 * Chỉ ghi vào vùng trống. Nếu sao chép đoạn sau bị lỗi, count
	 * không tăng nên bên đọc không thấy cả phần đã chép trước đó.
	 */
	if (copy_from_user(dev->buffer + tail, buf, first) ||
	    (len > first && copy_from_user(dev->buffer, buf + first, len - first))) {
		mutex_unlock(&dev->lock);
		return -EFAULT;
	}
	WRITE_ONCE(dev->count, dev->count + len);
	mutex_unlock(&dev->lock);
	wake_up_interruptible(&dev->readable);

	if (trace)
		pr_info("sbpipe: write, minor=%u, bytes=%zu\n", MINOR(dev->devt), len);
	return len;
}

static __poll_t sbpipe_poll(struct file *filp, poll_table *wait)
{
	struct sbpipe_device *dev = filp->private_data;
	__poll_t mask = 0;

	/* Đăng ký trước khi kiểm tra để không bỏ lỡ lần đánh thức. */
	poll_wait(filp, &dev->readable, wait);
	poll_wait(filp, &dev->writable, wait);
	mutex_lock(&dev->lock);
	if (dev->count)
		mask |= EPOLLIN | EPOLLRDNORM;
	if (dev->count < capacity)
		mask |= EPOLLOUT | EPOLLWRNORM;
	mutex_unlock(&dev->lock);
	return mask;
}

static const struct file_operations sbpipe_fops = {
	.owner   = THIS_MODULE,
	.open    = sbpipe_open,
	.release = sbpipe_release,
	.read    = sbpipe_read,
	.write   = sbpipe_write,
	.poll    = sbpipe_poll,
};

static void sbpipe_destroy(int n)
{
	while (n--) {
		device_destroy(sbclass, sbdevs[n].devt);
		cdev_del(&sbdevs[n].cdev);
		kvfree(sbdevs[n].buffer);
	}
	class_destroy(sbclass);
	unregister_chrdev_region(base_devt, NUM_DEVICES);
}

static int __init sbpipe_init(void)
{
	struct sbpipe_device *dev;
	struct device *node;
	int i, ret;

	if (capacity < ATOMIC_BYTES || (trace != 0 && trace != 1))
		return -EINVAL;
	ret = alloc_chrdev_region(&base_devt, 0, NUM_DEVICES, DEVICE_NAME);
	if (ret)
		return ret;
	sbclass = class_create(DEVICE_NAME);
	if (IS_ERR(sbclass)) {
		unregister_chrdev_region(base_devt, NUM_DEVICES);
		return PTR_ERR(sbclass);
	}

	for (i = 0; i < NUM_DEVICES; i++) {
		dev = &sbdevs[i];
		dev->devt = base_devt + i;
		dev->buffer = kvmalloc(capacity, GFP_KERNEL);
		if (!dev->buffer) {
			ret = -ENOMEM;
			goto err;
		}
		mutex_init(&dev->lock);
		init_waitqueue_head(&dev->readable);
		init_waitqueue_head(&dev->writable);
		cdev_init(&dev->cdev, &sbpipe_fops);
		dev->cdev.owner = THIS_MODULE;
		ret = cdev_add(&dev->cdev, dev->devt, 1);
		if (ret)
			goto err_buffer;
		node = device_create(sbclass, NULL, dev->devt, NULL, "sbpipe%d", i);
		if (IS_ERR(node)) {
			ret = PTR_ERR(node);
			cdev_del(&dev->cdev);
			goto err_buffer;
		}
	}
	pr_info("sbpipe: major=%u minors=0,1 capacity=%u\n", MAJOR(base_devt), capacity);
	return 0;

err_buffer:
	kvfree(dev->buffer);
err:
	sbpipe_destroy(i);
	return ret;
}

static void __exit sbpipe_exit(void)
{
	sbpipe_destroy(NUM_DEVICES);
	pr_info("sbpipe: unregistered\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("LDD Teaching Laboratory");
MODULE_AUTHOR("Nguyễn Văn Hà");
MODULE_DESCRIPTION("Two independent blocking FIFO character devices");

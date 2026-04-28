#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/mm.h>

#include "chardrv_netlink.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("RenatTOP");
MODULE_DESCRIPTION("Lab3: params + netlink + mmap + sysfs + seq_file");
MODULE_VERSION("1.0");

#define DRIVER_NAME   "chardrv_lab3"
#define CLASS_NAME    "chardrv_lab3"
#define DEVICE_COUNT  1
#define FRAG_SIZE     64
#define MMAP_SIZE     PAGE_SIZE

/* === Module parameters === */
static int major_param = 0;
module_param(major_param, int, 0444);
MODULE_PARM_DESC(major_param, "Preferred major number (0 = auto)");

static int max_chunks = 32;
static int max_chunks_set(const char *val, const struct kernel_param *kp)
{
    int new_val, ret;
    ret = kstrtoint(val, 10, &new_val);
    if (ret) return ret;
    if (new_val < 1 || new_val > 1024) {
        pr_warn("%s: max_chunks %d out of range [1..1024]\n",
                DRIVER_NAME, new_val);
        return -EINVAL;
    }
    max_chunks = new_val;
    pr_info("%s: max_chunks changed to %d\n", DRIVER_NAME, max_chunks);
    return 0;
}
static int max_chunks_get(char *buffer, const struct kernel_param *kp)
{ return sprintf(buffer, "%d\n", max_chunks); }
static const struct kernel_param_ops max_chunks_ops = {
    .set = max_chunks_set, .get = max_chunks_get,
};
module_param_cb(max_chunks, &max_chunks_ops, NULL, 0644);
MODULE_PARM_DESC(max_chunks, "Maximum number of chunks (callback-validated)");

/* === Структури === */
struct data_chunk {
    struct list_head list;
    size_t len;
    int idx;
    char data[FRAG_SIZE];
};

struct chardrv_dev {
    struct cdev cdev;
    struct list_head chunks;
    struct mutex lock;
    size_t total_size;
    int chunk_count;
    void *mmap_buffer;
};

static dev_t g_base_dev;
static int g_major;
static struct class *g_class;
static struct chardrv_dev g_dev;
static struct kobject *sysfs_kobj;
static struct proc_dir_entry *proc_entry;

/* === Helpers === */
static void free_all_chunks(struct chardrv_dev *dev)
{
    struct data_chunk *c, *t;
    list_for_each_entry_safe(c, t, &dev->chunks, list) {
        list_del(&c->list);
        kfree(c);
    }
    dev->total_size = 0;
    dev->chunk_count = 0;
}

/* === File operations === */
static int chardrv_open(struct inode *inode, struct file *file)
{
    file->private_data = &g_dev;
    if (file->f_flags & O_TRUNC) {
        mutex_lock(&g_dev.lock);
        free_all_chunks(&g_dev);
        mutex_unlock(&g_dev.lock);
    }
    return 0;
}

static int chardrv_release(struct inode *inode, struct file *file)
{ return 0; }

static ssize_t chardrv_write(struct file *file, const char __user *buf,
                             size_t count, loff_t *ppos)
{
    struct chardrv_dev *dev = file->private_data;
    size_t remaining = count, copied = 0, to_copy;
    const char __user *ubuf = buf;
    struct data_chunk *chunk;

    mutex_lock(&dev->lock);
    while (remaining > 0) {
        if (dev->chunk_count >= max_chunks) {
            pr_warn("%s: max_chunks (%d) reached\n", DRIVER_NAME, max_chunks);
            break;
        }
        chunk = kzalloc(sizeof(*chunk), GFP_KERNEL);
        if (!chunk) break;
        to_copy = min((size_t)FRAG_SIZE, remaining);
        if (copy_from_user(chunk->data, ubuf, to_copy)) {
            kfree(chunk);
            mutex_unlock(&dev->lock);
            return -EFAULT;
        }
        chunk->len = to_copy;
        chunk->idx = dev->chunk_count;
        INIT_LIST_HEAD(&chunk->list);
        list_add_tail(&chunk->list, &dev->chunks);
        dev->chunk_count++;
        dev->total_size += to_copy;
        copied += to_copy;
        remaining -= to_copy;
        ubuf += to_copy;
    }
    *ppos += copied;
    mutex_unlock(&dev->lock);
    return copied;
}
static ssize_t chardrv_read(struct file *file, char __user *buf,
                            size_t count, loff_t *ppos)
{
    struct chardrv_dev *dev = file->private_data;
    struct data_chunk *chunk;
    loff_t pos = *ppos;
    size_t copied = 0, chunk_off, n;

    mutex_lock(&dev->lock);
    if (pos >= dev->total_size) {
        mutex_unlock(&dev->lock);
        return 0;
    }
    list_for_each_entry(chunk, &dev->chunks, list) {
        if (pos >= chunk->len) { pos -= chunk->len; continue; }
        chunk_off = pos; pos = 0;
        while (chunk_off < chunk->len && copied < count) {
            n = min(chunk->len - chunk_off, count - copied);
            if (copy_to_user(buf + copied, chunk->data + chunk_off, n)) {
                mutex_unlock(&dev->lock);
                return -EFAULT;
            }
            copied += n;
            chunk_off += n;
        }
        if (copied >= count) break;
    }
    *ppos += copied;
    mutex_unlock(&dev->lock);
    return copied;
}

static int chardrv_mmap(struct file *file, struct vm_area_struct *vma)
{
    struct chardrv_dev *dev = file->private_data;
    unsigned long size = vma->vm_end - vma->vm_start;
    unsigned long pfn;

    if (size > MMAP_SIZE) return -EINVAL;
    pfn = virt_to_phys(dev->mmap_buffer) >> PAGE_SHIFT;
    if (remap_pfn_range(vma, vma->vm_start, pfn, size, vma->vm_page_prot))
        return -EAGAIN;
    pr_info("%s: mmap %lu bytes mapped\n", DRIVER_NAME, size);
    return 0;
}

static const struct file_operations chardrv_fops = {
    .owner   = THIS_MODULE,
    .open    = chardrv_open,
    .release = chardrv_release,
    .read    = chardrv_read,
    .write   = chardrv_write,
    .mmap    = chardrv_mmap,
};

/* === seq_file === */
static void *seq_start(struct seq_file *m, loff_t *pos)
{
    mutex_lock(&g_dev.lock);
    if (*pos == 0)
        seq_printf(m, "total_size=%zu chunk_count=%d max_chunks=%d\n",
                   g_dev.total_size, g_dev.chunk_count, max_chunks);
    if (*pos >= g_dev.chunk_count) return NULL;
    return seq_list_start(&g_dev.chunks, *pos);
}
static void *seq_next(struct seq_file *m, void *v, loff_t *pos)
{ return seq_list_next(v, &g_dev.chunks, pos); }
static void seq_stop(struct seq_file *m, void *v) { mutex_unlock(&g_dev.lock); }
static int seq_show(struct seq_file *m, void *v)
{
    struct data_chunk *c = list_entry(v, struct data_chunk, list);
    seq_printf(m, "chunk[%d]: len=%zu data=\"%.*s\"\n",
               c->idx, c->len, (int)min(c->len, (size_t)32), c->data);
    return 0;
}
static const struct seq_operations chardrv_seq_ops = {
    .start = seq_start, .next = seq_next, .stop = seq_stop, .show = seq_show,
};
static int proc_open(struct inode *i, struct file *f)
{ return seq_open(f, &chardrv_seq_ops); }
static const struct proc_ops proc_fops = {
    .proc_open = proc_open, .proc_read = seq_read,
    .proc_lseek = seq_lseek, .proc_release = seq_release,
};

/* === sysfs === */
static ssize_t total_size_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{ return sprintf(buf, "%zu\n", g_dev.total_size); }
static struct kobj_attribute total_size_attr = __ATTR_RO(total_size);

static ssize_t chunk_count_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{ return sprintf(buf, "%d\n", g_dev.chunk_count); }
static struct kobj_attribute chunk_count_attr = __ATTR_RO(chunk_count);

static ssize_t clear_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{ return sprintf(buf, "write '1' to clear\n"); }
static ssize_t clear_store(struct kobject *k, struct kobj_attribute *a,
                           const char *buf, size_t count)
{
    if (buf[0] == '1') {
        mutex_lock(&g_dev.lock);
        free_all_chunks(&g_dev);
        mutex_unlock(&g_dev.lock);
        pr_info("%s: cleared via sysfs\n", DRIVER_NAME);
    }
    return count;
}
static struct kobj_attribute clear_attr = __ATTR(clear, 0664, clear_show, clear_store);
static struct attribute *sysfs_attrs[] = {
    &total_size_attr.attr, &chunk_count_attr.attr, &clear_attr.attr, NULL,
};
static struct attribute_group sysfs_group = { .attrs = sysfs_attrs };

/* === Init / Exit === */
static int __init lab3_init(void)
{
    int ret;
    dev_t devno;
    struct device *device;

    pr_info("%s: init (major_param=%d, max_chunks=%d)\n",
            DRIVER_NAME, major_param, max_chunks);

    if (major_param > 0) {
        devno = MKDEV(major_param, 0);
        ret = register_chrdev_region(devno, DEVICE_COUNT, DRIVER_NAME);
    } else {
        ret = alloc_chrdev_region(&devno, 0, DEVICE_COUNT, DRIVER_NAME);
    }
    if (ret) return ret;
    g_base_dev = devno;
    g_major = MAJOR(devno);

    INIT_LIST_HEAD(&g_dev.chunks);
    mutex_init(&g_dev.lock);
    cdev_init(&g_dev.cdev, &chardrv_fops);
    g_dev.cdev.owner = THIS_MODULE;
    ret = cdev_add(&g_dev.cdev, devno, 1);
    if (ret) goto err_chrdev;

    g_class = class_create(CLASS_NAME);
    if (IS_ERR(g_class)) { ret = PTR_ERR(g_class); goto err_cdev; }
    device = device_create(g_class, NULL, devno, NULL, "chardrv_lab3");
    if (IS_ERR(device)) { ret = PTR_ERR(device); goto err_class; }

    g_dev.mmap_buffer = kzalloc(MMAP_SIZE, GFP_KERNEL);
    if (!g_dev.mmap_buffer) { ret = -ENOMEM; goto err_device; }
    strcpy((char *)g_dev.mmap_buffer, "Hello from kernel mmap buffer!\n");

    proc_entry = proc_create("chardrv_lab3", 0444, NULL, &proc_fops);
    if (!proc_entry) { ret = -ENOMEM; goto err_mmap; }

    sysfs_kobj = kobject_create_and_add("chardrv_lab3", kernel_kobj);
    if (!sysfs_kobj) { ret = -ENOMEM; goto err_proc; }
    ret = sysfs_create_group(sysfs_kobj, &sysfs_group);
    if (ret) goto err_kobj;

    /* Netlink ініціалізується окремою функцією з chardrv_netlink.c */
    ret = chardrv_netlink_init();
    if (ret) goto err_sysfs;

    pr_info("%s: init OK, major=%d\n", DRIVER_NAME, g_major);
    return 0;

err_sysfs:
    sysfs_remove_group(sysfs_kobj, &sysfs_group);
err_kobj:
    kobject_put(sysfs_kobj);
err_proc:
    proc_remove(proc_entry);
err_mmap:
    kfree(g_dev.mmap_buffer);
err_device:
    device_destroy(g_class, devno);
err_class:
    class_destroy(g_class);
err_cdev:
    cdev_del(&g_dev.cdev);
err_chrdev:
    unregister_chrdev_region(devno, DEVICE_COUNT);
    return ret;
}

static void __exit lab3_exit(void)
{
    chardrv_netlink_exit();
    sysfs_remove_group(sysfs_kobj, &sysfs_group);
    kobject_put(sysfs_kobj);
    proc_remove(proc_entry);
    kfree(g_dev.mmap_buffer);
    device_destroy(g_class, g_base_dev);
    class_destroy(g_class);
    cdev_del(&g_dev.cdev);
    free_all_chunks(&g_dev);
    unregister_chrdev_region(g_base_dev, DEVICE_COUNT);
    pr_info("%s: exit\n", DRIVER_NAME);
}

module_init(lab3_init);
module_exit(lab3_exit);

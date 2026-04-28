# chardrv_lab3 - Комплексний драйвер ядра Linux

## Огляд

`chardrv_lab3` - навчальний драйвер ядра Linux, що демонструє основні методи доступу userspace-програм до пам'яті ядра та механізми діагностики стану драйвера. Об'єднує сім різних підсистем ядра в одному модулі. Зібрано та протестовано на платі Raspberry Pi 4 під керуванням образу Yocto Scarthgap (ядро Linux 6.6.63).

**Реалізована функціональність:**
- Символьний пристрій `/dev/chardrv_lab3` з фрагментованим зберіганням даних у linked list
- Параметри модуля з callback-валідацією (`module_param_cb`)
- Чотири варіанти Netlink-сокетів для обміну з userspace
- `mmap` - пряме відображення kernel-пам'яті у userspace
- `sysfs` - діагностичні атрибути в `/sys/kernel/chardrv_lab3/`
- `seq_file` - послідовний вивід стану через `/proc/chardrv_lab3`
- Підтримка асинхронного I/O через `io_uring` (без додаткового коду)

---

## Структура проєкту

```
recipes-kernel/chardrv-lab3/
├── chardrv-lab3_1.0.bb           # Yocto-рецепт для модуля
└── files/
    ├── Makefile                   # збирає 2 .c у 1 .ko
    ├── chardrv_lab3.c             # основна логіка (~344 рядки)
    ├── chardrv_netlink.c          # 4 Netlink-обробники (~155 рядків)
    ├── chardrv_netlink.h          # спільні декларації
    └── user_tools/                # userspace-утиліти
        ├── netlink_v1.c           # echo-обмін
        ├── netlink_v2.c           # атрибути + ітератор
        ├── netlink_v3.c           # nla_policy для рядків
        ├── netlink_v4.c           # nested-атрибути
        ├── nmap_test.c            # тест mmap
        └── iouring_test.c         # асинхронний I/O
```

---

## Теоретична база

### Чому потрібно стільки механізмів обміну з userspace?

Linux пропонує **багато способів** взаємодії userspace-програм з ядром, і кожен оптимальний для різних задач:

| Механізм | Призначення |
|---|---|
| `read`/`write` | Потокова передача даних |
| `ioctl` | Команди керування з параметрами |
| `mmap` | Прямий доступ до пам'яті |
| `sysfs` | Атрибути конфігурації |
| `procfs` | Діагностика, статистика |
| `Netlink` | Двостороння подієва шина |
| `io_uring` | Асинхронний I/O масштабу |

Цей драйвер демонструє переважну більшість з них.

### Пам'ять ядра vs пам'ять користувача

Ядро та userspace-процеси мають **різні адресні простори**. Userspace-вказівник (наприклад, `char *buf`) не має сенсу в ядрі - він вказує на іншу мапу пам'яті. Тому ядро не може просто `memcpy(kernel_buf, user_buf, n)` - потрібні спеціальні функції:

- `copy_from_user()` - безпечне копіювання userspace → kernel
- `copy_to_user()` - безпечне копіювання kernel → userspace
- `mmap` - створює спільне відображення фізичної сторінки в обох просторах (без копіювання)

---

## Файл 1: `chardrv_netlink.h` - спільні декларації

Цей заголовок включається і в kernel-код, і в userspace-утиліти. Містить **протокольні константи**, що мають бути однаковими з обох сторін, інакше повідомлення не будуть розпізнані.

```c
#define NETLINK_CHARDRV_V1  28  /* простий */
#define NETLINK_CHARDRV_V2  29  /* attr + iterator */
#define NETLINK_CHARDRV_V3  30  /* policy + 2 strings */
#define NETLINK_CHARDRV_V4  31  /* nested під vendor */
```

Номери Netlink-протоколів. Linux має ~32 слоти для різних протоколів; стандартні (`NETLINK_ROUTE=0`, `NETLINK_AUDIT=9`, `NETLINK_CRYPTO=21`...) зайняті, залишаються вільні номери у верхньому діапазоні. Кожен сокет використовує власний номер, тому ядро правильно маршрутизує повідомлення до відповідного обробника.

```c
enum {
    CHARDRV_ATTR_UNSPEC,
    CHARDRV_ATTR_NAME,       /* NLA_STRING */
    CHARDRV_ATTR_VALUE,      /* NLA_STRING */
    CHARDRV_ATTR_INT,        /* NLA_U32 */
    __CHARDRV_ATTR_MAX,
};
#define CHARDRV_ATTR_MAX (__CHARDRV_ATTR_MAX - 1)
```

Типи атрибутів для V2/V3 повідомлень. Атрибут - це структура **TLV (Type-Length-Value)**: тип каже що це за дані, довжина - скільки байтів, далі самі дані. Перший елемент `_UNSPEC` (= 0) ніколи не використовується (Netlink-конвенція). Останній `__MAX` (з підкресленнями) - службовий, використовується лише для розрахунку розміру масивів. Реальні типи: `_NAME`, `_VALUE`, `_INT`.

```c
enum {
    CHARDRV_VENDOR_UNSPEC,
    CHARDRV_VENDOR_NESTED,   /* NLA_NESTED */
    __CHARDRV_VENDOR_MAX,
};
enum {
    CHARDRV_NESTED_UNSPEC,
    CHARDRV_NESTED_KEY,
    CHARDRV_NESTED_VAL,
    __CHARDRV_NESTED_MAX,
};
```

Типи для V4 (nested). Зовнішній рівень - `VENDOR_NESTED` - це обгортка-контейнер. Всередині неї лежать атрибути внутрішнього рівня - `NESTED_KEY` та `NESTED_VAL`. Структура: `[VENDOR_NESTED → [KEY, VAL]]`.

```c
#ifdef __KERNEL__
int  chardrv_netlink_init(void);
void chardrv_netlink_exit(void);
#endif
```

Прототипи функцій ініціалізації/деініціалізації Netlink-частини. `#ifdef __KERNEL__` гарантує, що ці прототипи видимі **тільки в kernel-коді** (макрос автоматично визначений при компіляції модулів ядра). Userspace-утиліти включають той самий заголовок, але прототипи їм не потрібні - вони бачать лише константи та enum'и.

---

## Файл 2: `chardrv_lab3.c` - основний модуль

### 2.1. Заголовки

```c
#include <linux/module.h>    /* MODULE_LICENSE, module_init/exit, module_param */
#include <linux/fs.h>        /* file_operations, alloc_chrdev_region */
#include <linux/cdev.h>      /* cdev_init, cdev_add */
#include <linux/device.h>    /* class_create, device_create */
#include <linux/slab.h>      /* kzalloc, kfree */
#include <linux/uaccess.h>   /* copy_from_user, copy_to_user */
#include <linux/list.h>      /* struct list_head */
#include <linux/mutex.h>     /* mutex_lock, mutex_unlock */
#include <linux/proc_fs.h>   /* proc_create, proc_remove */
#include <linux/seq_file.h>  /* seq_printf, seq_operations */
#include <linux/kobject.h>   /* kobject_create_and_add */
#include <linux/sysfs.h>     /* sysfs_create_group, kobj_attribute */
#include <linux/mm.h>        /* remap_pfn_range, virt_to_phys */
#include "chardrv_netlink.h" /* наші протокольні декларації */
```

Кожен `<linux/*.h>` дає доступ до конкретної підсистеми ядра. Кількість заголовків відображає кількість використаних механізмів - ~12 заголовків для семи підсистем.

### 2.2. Метадані модуля

```c
MODULE_LICENSE("GPL");
MODULE_AUTHOR("RenatTOP");
MODULE_DESCRIPTION("Lab3: params + netlink + mmap + sysfs + seq_file");
MODULE_VERSION("1.0");
```

### 2.3. Константи

```c
#define DRIVER_NAME   "chardrv_lab3"   /* ім'я для логів та реєстрації */
#define CLASS_NAME    "chardrv_lab3"   /* для /sys/class/<name>/ */
#define DEVICE_COUNT  1                /* один екземпляр пристрою */
#define FRAG_SIZE     64               /* розмір фрагмента у байтах */
#define MMAP_SIZE     PAGE_SIZE        /* розмір mmap-буфера = 4 КБ */
```

`PAGE_SIZE` - константа ядра, що дорівнює розміру сторінки пам'яті MMU (4096 байт на ARM/x86). Mmap працює на рівні сторінок, тому використання `PAGE_SIZE` гарантує правильне вирівнювання.

### 2.4. Module parameter: `major_param` (звичайний)

```c
static int major_param = 0;
module_param(major_param, int, 0444);
MODULE_PARM_DESC(major_param, "Preferred major number (0 = auto)");
```

 `module_param` створює параметр модуля - змінну, значення якої можна задати при завантаженні: `insmod chardrv_lab3.ko major_param=240`.

**Аргументи:**
- `major_param` - ім'я змінної
- `int` - тип
- `0444` - права доступу до `/sys/module/chardrv_lab3/parameters/major_param`. `0444` = read-only для всіх. Тобто параметр можна тільки прочитати, але не змінити після завантаження. Це логічно - major-номер не має сенсу змінювати під час роботи драйвера.

`MODULE_PARM_DESC` - опис, що показується в `modinfo`.

### 2.5. Module parameter: `max_chunks` (з callback)

Параметр з валідацією.

```c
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
```

Callback-функція, яка викликається коли користувач **записує** нове значення в `/sys/module/chardrv_lab3/parameters/max_chunks`. Звичайний `module_param` не дає цього робити - там значення змінюється без перевірок.

- `kstrtoint(val, 10, &new_val)` - конвертує рядок у число (база 10). Якщо некоректно (літери замість цифр) - повертає помилку.
- Перевірка діапазону `[1..1024]` - захищаємо від абсурдних значень. `pr_warn` логує попередження, `-EINVAL` каже userspace що це невалідний аргумент → shell виведе `Invalid argument`.
- Якщо все ок - оновлюємо змінну і логуємо.

```c
static int max_chunks_get(char *buffer, const struct kernel_param *kp)
{ return sprintf(buffer, "%d\n", max_chunks); }
```

Callback для **читання**: `cat /sys/module/.../max_chunks` викликає його. Просто форматуємо число у текст.

```c
static const struct kernel_param_ops max_chunks_ops = {
    .set = max_chunks_set, .get = max_chunks_get,
};
module_param_cb(max_chunks, &max_chunks_ops, NULL, 0644);
```

`module_param_cb` (з `_cb` = "callback") - версія з власними обробниками. Замість простого "записати в змінну" викликаються наші `set`/`get`. Права `0644` - read для всіх, write для root (через sudo).

### 2.6. Структури даних

```c
struct data_chunk {
    struct list_head list;   /* для linked list */
    size_t len;              /* реальна довжина даних */
    int idx;                 /* порядковий номер для seq_file */
    char data[FRAG_SIZE];    /* буфер 64 байти */
};
```

**Чому фрагменти, а не один великий буфер?** Якщо користувач записує мегабайт даних, ми не хочемо одразу запитувати у ядра суцільний мегабайт пам'яті - це може бути неможливим (фрагментація). Замість цього ділимо на маленькі шматки по 64 байти, кожен в окремій структурі, з'єднані в linked list. Кожен `kzalloc(sizeof(*chunk))` - лише ~88 байт.

```c
struct chardrv_dev {
    struct cdev cdev;            /* об'єкт символьного пристрою */
    struct list_head chunks;     /* голова списку фрагментів */
    struct mutex lock;           /* захист від race conditions */
    size_t total_size;           /* загальний обсяг даних */
    int chunk_count;             /* кількість фрагментів */
    void *mmap_buffer;           /* буфер для mmap */
};
```

`struct cdev` - об'єкт ядра, що зв'язує major/minor номери з нашим `file_operations`. `struct mutex` - для синхронізації; `struct list_head` - голова двозв'язного списку.

### 2.7. Глобальні змінні

```c
static dev_t g_base_dev;            /* major+minor у одному числі */
static int g_major;                 /* лише major */
static struct class *g_class;       /* для /sys/class/ */
static struct chardrv_dev g_dev;    /* єдиний екземпляр */
static struct kobject *sysfs_kobj;  /* для /sys/kernel/ */
static struct proc_dir_entry *proc_entry;
```

`static` обмежує область видимості файлом - це стандарт для модулів ядра (запобігає конфліктам з іншими модулями).

### 2.8. Helper: звільнення фрагментів

```c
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
```

Звичайний `list_for_each_entry` зберігає посилання на наступний елемент **через поточний** (`current->next`). Якщо ми видаляємо `current` через `list_del` + `kfree`, посилання `next` стає невалідним → use-after-free → крах ядра. `_safe` бере наступний елемент **наперед** у тимчасову змінну `t`, тому видалення `c` безпечне.

### 2.9. File operation: `open`

```c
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
```

1. `file->private_data` - стандартний слот для контексту, що зберігається протягом усього часу відкриття файлу. Записуємо туди наш `g_dev`, щоб `read`/`write` могли отримати його без глобального пошуку.
2. Перевірка `O_TRUNC`: коли shell виконує `echo "x" > /dev/chardrv_lab3`, він відкриває файл з прапорцями `O_WRONLY | O_CREAT | O_TRUNC`. `O_TRUNC` каже "очисти існуючий вміст". Ми це робимо вручну - звільняємо linked list. При `>>` (append) `O_TRUNC` немає, тому дані накопичуються.

Mutex: `free_all_chunks` модифікує спільний linked list. Якщо один процес робить `open` (з очищенням), а інший саме читає - без блокування буде гонка даних → крах.

### 2.10. File operation: `write`

```c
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
```


1. **Цикл `while (remaining > 0)`** - userspace може записати скільки завгодно за раз; ділимо на фрагменти по 64 байти.

2. **Перевірка `chunk_count >= max_chunks`** - використовуємо параметр модуля як обмеження. Якщо досягли ліміту - припиняємо приймати дані. Це демонстрація того, як `max_chunks` впливає на поведінку.

3. **`kzalloc(sizeof(*chunk), GFP_KERNEL)`** - виділяє пам'ять у kernel-просторі та обнуляє її. `GFP_KERNEL` - стандартний прапорець, дозволяє ядру "спати" (засинати) при нестачі пам'яті. Не можна використовувати в IRQ-контексті (там потрібен `GFP_ATOMIC`).

4. **`min(FRAG_SIZE, remaining)`** - копіюємо рівно стільки, скільки поміститься у фрагмент.

5. **`copy_from_user(kernel_dst, user_src, n)`** - **найважливіша функція**. Кadre переклад даних з userspace у kernel. Повертає 0 при успіху, або кількість **нескопійованих** байтів при помилці. Простий `memcpy` тут не спрацює - userspace-вказівник може посилатися на сторінку, що вивантажена в swap; `copy_from_user` обробляє page faults.

6. **`list_add_tail(&chunk->list, &dev->chunks)`** - додає фрагмент у кінець списку. `_tail` гарантує FIFO порядок: якщо записано "ABC" потім "DEF", при читанні буде "ABCDEF", а не навпаки.

7. **Інкрементуємо лічильники** і просуваємо вказівник у userspace-буфері.

8. **`*ppos += copied`** - оновлюємо позицію файлу (для `lseek`).

9. **Повертаємо `copied`** - кількість успішно записаних байтів. Userspace-функція `write()` поверне саме це число.

### 2.11. File operation: `read`

```c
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
        return 0;  /* EOF */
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
```


1. **Перевірка EOF**: якщо позиція файлу `*ppos` досягла кінця даних - повертаємо 0 (стандартний сигнал "кінець файлу"). `cat` побачить це і завершиться.

2. **Перший цикл - пошук стартового фрагмента**: ітеруємо по всіх фрагментах, віднімаючи їх довжину від `pos`. Коли `pos < chunk->len` - знайшли в якому фрагменті лежить наша позиція, і `pos` тепер показує зміщення **в межах** цього фрагмента.

3. **Другий цикл - копіювання даних**: копіюємо з поточного фрагмента, починаючи з `chunk_off`. Коли поточний фрагмент вичерпано - переходимо до наступного через зовнішній цикл.

4. **`copy_to_user`** - дзеркальна функція до `copy_from_user`: kernel → userspace.

### 2.12. File operation: `mmap`

```c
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
```

`vma` - структура, що описує запитуваний регіон віртуальної пам'яті в userspace. Userspace-функція `mmap(NULL, 4096, ...)` створює таку структуру.

1. **`size`** - обсяг запитуваної пам'яті. Перевіряємо що не перевищує наш буфер.

2. **`virt_to_phys(dev->mmap_buffer)`** - конвертує kernel-virtual адресу буфера у фізичну. Mmap працює з фізичними сторінками, не віртуальними.

3. **`>> PAGE_SHIFT`** = ділення на `PAGE_SIZE` (4096). Результат - `pfn` (Page Frame Number) - порядковий номер сторінки в фізичній пам'яті.

4. **`remap_pfn_range(vma, start_addr, pfn, size, perms)`** - **серце mmap**. Створює запис у таблиці сторінок процесу userspace, що **прив'язує** його віртуальні адреси до тих самих фізичних сторінок, де лежить наш kernel-буфер. Тепер userspace бачить ту саму пам'ять - без копіювання.

`read`/`write` копіюють дані: `kernel buffer → user buffer` (8 КБ → 8 КБ копіювання). `mmap` робить **zero-copy**: userspace **вже** має доступ до пам'яті ядра. Це ідеально для великих обсягів даних або драйверів, що часто оновлюють стан (frame buffer відеокарти, наприклад).

### 2.13. `file_operations`

```c
static const struct file_operations chardrv_fops = {
    .owner   = THIS_MODULE,
    .open    = chardrv_open,
    .release = chardrv_release,
    .read    = chardrv_read,
    .write   = chardrv_write,
    .mmap    = chardrv_mmap,
};
```

Таблиця функцій, що реалізують операції з нашим файлом пристрою. Ядро викликає їх, коли userspace робить відповідні системні виклики (`open`, `read`, `write`, `mmap`, `close`).

### 2.14. seq_file: послідовний вивід у procfs

```c
static void *seq_start(struct seq_file *m, loff_t *pos)
{
    mutex_lock(&g_dev.lock);
    if (*pos == 0)
        seq_printf(m, "total_size=%zu chunk_count=%d max_chunks=%d\n",
                   g_dev.total_size, g_dev.chunk_count, max_chunks);
    if (*pos >= g_dev.chunk_count) return NULL;
    return seq_list_start(&g_dev.chunks, *pos);
}
```

seq_file Це фреймворк для генерації послідовного текстового виводу. Замість того, щоб формувати весь текст одразу в один великий буфер, seq_file **викликає `show()` для кожного елемента окремо** і автоматично обробляє часткові читання, переповнення буфера тощо.

`seq_start` - викликається на початку читання. Тут ми блокуємо mutex, друкуємо заголовок (тільки на першій ітерації), та повертаємо вказівник на перший елемент списку через `seq_list_start`.

```c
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
```

- `seq_next` - наступний елемент у списку
- `seq_stop` - викликається в кінці; розблоковуємо mutex
- `seq_show` - генерує один рядок виводу для одного елемента. `list_entry` (синонім `container_of`) дістає batьківську структуру з вказівника на `list_head`. `%.*s` - обмежений вивід рядка (бо не гарантовано null-terminated).

```c
static const struct seq_operations chardrv_seq_ops = {
    .start = seq_start, .next = seq_next, .stop = seq_stop, .show = seq_show,
};
static int proc_open(struct inode *i, struct file *f)
{ return seq_open(f, &chardrv_seq_ops); }
static const struct proc_ops proc_fops = {
    .proc_open = proc_open, .proc_read = seq_read,
    .proc_lseek = seq_lseek, .proc_release = seq_release,
};
```

Реєструємо обробники. `proc_open` - наш кастомний (підключає seq_file через `seq_open`); решта - стандартні з seq_file API.

### 2.15. sysfs: атрибути

```c
static ssize_t total_size_show(struct kobject *k, struct kobj_attribute *a, char *buf)
{ return sprintf(buf, "%zu\n", g_dev.total_size); }
static struct kobj_attribute total_size_attr = __ATTR_RO(total_size);
```

`__ATTR_RO` - макрос для read-only атрибута. Створює `struct kobj_attribute` з правами 0444 і прив'язує до нашої функції `total_size_show`. Ім'я атрибута (`total_size`) має збігатися з ім'ям функції-показу (`total_size_show`) без `_show` - це конвенція.

```c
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
```

`clear` - read-write атрибут. При `cat /sys/.../clear` виводиться інструкція; при `echo 1 > /sys/.../clear` спрацьовує очищення. `__ATTR(name, mode, show, store)` - повна форма (на відміну від `__ATTR_RO`).

```c
static struct attribute *sysfs_attrs[] = {
    &total_size_attr.attr, &chunk_count_attr.attr, &clear_attr.attr, NULL,
};
static struct attribute_group sysfs_group = { .attrs = sysfs_attrs };
```

Збираємо всі атрибути в групу. `NULL` в кінці - sentinel (маркер кінця масиву). Реєстрація через `sysfs_create_group` атомарна - або всі атрибути створюються, або ніяких.

### 2.16. `init`: розгортання всього стеку

```c
static int __init lab3_init(void)
{
    int ret;
    dev_t devno;
    struct device *device;

    pr_info("%s: init (major_param=%d, max_chunks=%d)\n",
            DRIVER_NAME, major_param, max_chunks);

    /* 1. Виділення major/minor */
    if (major_param > 0) {
        devno = MKDEV(major_param, 0);
        ret = register_chrdev_region(devno, DEVICE_COUNT, DRIVER_NAME);
    } else {
        ret = alloc_chrdev_region(&devno, 0, DEVICE_COUNT, DRIVER_NAME);
    }
    if (ret) return ret;
    g_base_dev = devno;
    g_major = MAJOR(devno);
```

Тернарний вибір: якщо параметр `major_param` явно вказано - використовуємо `register_` (резервуємо саме цей major); інакше `alloc_` (ядро обирає вільний). Це гнучкість - можна примусити певний major для тестів.

```c
    /* 2. Реєстрація cdev */
    INIT_LIST_HEAD(&g_dev.chunks);
    mutex_init(&g_dev.lock);
    cdev_init(&g_dev.cdev, &chardrv_fops);
    g_dev.cdev.owner = THIS_MODULE;
    ret = cdev_add(&g_dev.cdev, devno, 1);
    if (ret) goto err_chrdev;

    /* 3. Створення class + device для udev */
    g_class = class_create(CLASS_NAME);
    if (IS_ERR(g_class)) { ret = PTR_ERR(g_class); goto err_cdev; }
    device = device_create(g_class, NULL, devno, NULL, "chardrv_lab3");
    if (IS_ERR(device)) { ret = PTR_ERR(device); goto err_class; }
```

Стандартний sequence з ЛР2 - `cdev_init` + `cdev_add` + `class_create` + `device_create` створює `/dev/chardrv_lab3` автоматично через udev.

```c
    /* 4. Mmap-буфер */
    g_dev.mmap_buffer = kzalloc(MMAP_SIZE, GFP_KERNEL);
    if (!g_dev.mmap_buffer) { ret = -ENOMEM; goto err_device; }
    strcpy((char *)g_dev.mmap_buffer, "Hello from kernel mmap buffer!\n");
```

Виділяємо сторінку пам'яті для mmap і записуємо туди початкове повідомлення. Userspace при першому `mmap` зможе його прочитати.

```c
    /* 5. procfs (seq_file) */
    proc_entry = proc_create("chardrv_lab3", 0444, NULL, &proc_fops);
    if (!proc_entry) { ret = -ENOMEM; goto err_mmap; }

    /* 6. sysfs */
    sysfs_kobj = kobject_create_and_add("chardrv_lab3", kernel_kobj);
    if (!sysfs_kobj) { ret = -ENOMEM; goto err_proc; }
    ret = sysfs_create_group(sysfs_kobj, &sysfs_group);
    if (ret) goto err_kobj;

    /* 7. Netlink */
    ret = chardrv_netlink_init();
    if (ret) goto err_sysfs;

    pr_info("%s: init OK, major=%d\n", DRIVER_NAME, g_major);
    return 0;
```

Послідовно ініціалізуємо procfs, sysfs, Netlink. Кожен крок перевіряється - при помилці переходимо до відповідного `goto err_...` для відкату всіх попередніх кроків.

```c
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
```

**Класичний "goto cleanup" pattern.** Кожна мітка звільняє те, що було проініціалізовано до помилки. Порядок зворотний до ініціалізації. Це канонічний стиль обробки помилок у ядрі Linux - на відміну від C++ exceptions, тут потрібно вручну відкатувати все.

### 2.17. `exit`: чисте вивантаження

```c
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
```

Зворотний порядок до ініціалізації. `free_all_chunks` обов'язково - інакше витік пам'яті при `rmmod`.

---

## Файл 3: `chardrv_netlink.c` - обробники Netlink

### 3.1. Загальна архітектура

Створюємо **4 окремі kernel-сокети**, кожен зі своїм handler'ом. Userspace надсилає повідомлення на конкретний номер протоколу (V1=28, V2=29, ...) - ядро викликає відповідний `nl_vN_recv`.

```c
static struct sock *nl_v1, *nl_v2, *nl_v3, *nl_v4;
```

`struct sock *` - netlink-сокет на стороні ядра. Зберігаємо чотири окремих, бо вони різних протоколів.

### 3.2. Варіант 1: простий echo

```c
static void nl_v1_recv(struct sk_buff *skb)
{
    struct nlmsghdr *nlh = nlmsg_hdr(skb);
    int pid = nlh->nlmsg_pid;
    char *payload = nlmsg_data(nlh);
    int len = nlmsg_len(nlh);
    struct sk_buff *out;
    struct nlmsghdr *onlh;

    pr_info("%s[v1]: from pid=%d len=%d data=\"%.*s\"\n",
            LOG_PFX, pid, len, len, payload);

    out = nlmsg_new(len, GFP_KERNEL);
    if (!out) return;
    onlh = nlmsg_put(out, 0, 0, NLMSG_DONE, len, 0);
    memcpy(nlmsg_data(onlh), payload, len);
    nlmsg_unicast(nl_v1, out, pid);
}
```

**Розбір:**

1. **`skb`** (socket buffer) - стандартна структура Linux для мережевих пакетів. Netlink використовує ту саму інфраструктуру.

2. **`nlmsg_hdr(skb)`** - отримуємо заголовок Netlink-повідомлення з skb.

3. **`nlh->nlmsg_pid`** - PID процесу-відправника. Ядро потрібен для `nlmsg_unicast` (відправити назад).

4. **`nlmsg_data(nlh)`** + **`nlmsg_len(nlh)`** - payload (дані без заголовка) і його довжина.

5. **Створюємо response skb**:
   - `nlmsg_new(len, GFP_KERNEL)` - виділяє skb потрібного розміру
   - `nlmsg_put` - додає Netlink-заголовок до skb. Аргументи: skb, pid (0 = ядро), seq, type (`NLMSG_DONE` - стандартний "повідомлення"), payload size, flags
   - `memcpy` - копіюємо вхідні дані в новий skb (echo!)
   - `nlmsg_unicast(sock, skb, pid)` - надсилаємо назад процесу з PID

### 3.3. Варіант 2: атрибути + ітератор

```c
static void nl_v2_recv(struct sk_buff *skb)
{
    struct nlmsghdr *nlh = nlmsg_hdr(skb);
    int pid = nlh->nlmsg_pid;
    struct nlattr *nla;
    int rem;

    pr_info("%s[v2]: from pid=%d, parsing attrs...\n", LOG_PFX, pid);
    nla_for_each_attr(nla, nlmsg_data(nlh), nlmsg_len(nlh), rem) {
        switch (nla_type(nla)) {
        case CHARDRV_ATTR_NAME:
            pr_info("%s[v2]: NAME = \"%s\"\n",
                    LOG_PFX, (char *)nla_data(nla));
            break;
        case CHARDRV_ATTR_INT:
            pr_info("%s[v2]: INT = %u\n", LOG_PFX, nla_get_u32(nla));
            break;
        default:
            pr_info("%s[v2]: unknown attr type=%d\n",
                    LOG_PFX, nla_type(nla));
        }
    }
}
```

Userspace надсилає не сирі байти, а **структуровані атрибути** - масив TLV-записів. Кожен містить тип, довжину, дані.

**`nla_for_each_attr`** - макрос-ітератор. Він автоматично:
- Знаходить початок масиву атрибутів у payload
- Перевіряє коректність кожного запису (не вийшов за межі повідомлення)
- Ітерує доти, поки не закінчаться дані (`rem` - лічильник залишку)

**`nla_type(nla)`** - витягує тип атрибута. Через `switch` обробляємо кожен тип окремо.

**`nla_data(nla)`** - вказівник на дані атрибута (без заголовка).
**`nla_get_u32(nla)`** - спеціальна функція для u32, обробляє вирівнювання та конвертацію.

**Перевага підходу:** легко розширювати - додавай нові `case` для нових типів. Не потрібно знати порядок атрибутів - userspace може надсилати їх у будь-якій послідовності.

### 3.4. Варіант 3: nla_policy

```c
static const struct nla_policy chardrv_v3_policy[CHARDRV_ATTR_MAX + 1] = {
    [CHARDRV_ATTR_NAME]  = { .type = NLA_STRING, .len = 64 },
    [CHARDRV_ATTR_VALUE] = { .type = NLA_STRING, .len = 64 },
};
```

Декларативний опис очікуваних атрибутів. Це масив, де **індекс** - тип атрибута, а значення - обмеження:
- `.type = NLA_STRING` - атрибут має бути рядком
- `.len = 64` - максимальна довжина 64 байти

Інші типи: `NLA_U8`, `NLA_U16`, `NLA_U32`, `NLA_U64`, `NLA_BINARY`, `NLA_FLAG`, `NLA_NESTED` тощо.

```c
static void nl_v3_recv(struct sk_buff *skb)
{
    struct nlmsghdr *nlh = nlmsg_hdr(skb);
    struct nlattr *tb[CHARDRV_ATTR_MAX + 1];
    int ret;

    ret = nla_parse(tb, CHARDRV_ATTR_MAX, nlmsg_data(nlh), nlmsg_len(nlh),
                    chardrv_v3_policy, NULL);
    if (ret) {
        pr_err("%s[v3]: nla_parse failed: %d\n", LOG_PFX, ret);
        return;
    }
    if (tb[CHARDRV_ATTR_NAME])
        pr_info("%s[v3]: NAME = \"%s\"\n",
                LOG_PFX, (char *)nla_data(tb[CHARDRV_ATTR_NAME]));
    if (tb[CHARDRV_ATTR_VALUE])
        pr_info("%s[v3]: VALUE = \"%s\"\n",
                LOG_PFX, (char *)nla_data(tb[CHARDRV_ATTR_VALUE]));
}
```


`tb[]` (table) - **масив-таблиця**, що індексується типом атрибута. `tb[CHARDRV_ATTR_NAME]` буде вказівником на знайдений атрибут (або NULL, якщо userspace його не надіслав).

**`nla_parse(tb, max_type, data, len, policy, extack)`**:
1. Бере сирі байти повідомлення
2. Парсить атрибути за TLV-форматом
3. **Валідує** кожен через `policy`: тип, довжину
4. Розкладає по таблиці `tb[]` за типом
5. Якщо щось не пройшло валідацію - повертає `-EINVAL`

**Ключова перевага над V2:** автоматична валідація. Якщо userspace надсилає рядок довжиною 100 байт замість 64 - `nla_parse` відхиляє все повідомлення з помилкою. У V2 ми б отримали "сміттєві" дані без попередження.

**Зручність доступу:** замість послідовної ітерації - random access за типом. `tb[CHARDRV_ATTR_NAME]` прямо дає атрибут.

### 3.5. Варіант 4: nested attributes

```c
static const struct nla_policy chardrv_nested_policy[CHARDRV_NESTED_MAX + 1] = {
    [CHARDRV_NESTED_KEY] = { .type = NLA_STRING, .len = 32 },
    [CHARDRV_NESTED_VAL] = { .type = NLA_STRING, .len = 64 },
};
static const struct nla_policy chardrv_vendor_policy[CHARDRV_VENDOR_MAX + 1] = {
    [CHARDRV_VENDOR_NESTED] = { .type = NLA_NESTED },
};
```

**Дві політики**:
- `vendor_policy` - описує **зовнішній** рівень. Очікується один атрибут `VENDOR_NESTED` типу `NLA_NESTED` (контейнер).
- `nested_policy` - описує **внутрішній** рівень всередині контейнера: `KEY` (32 байти) та `VAL` (64 байти).

```c
static void nl_v4_recv(struct sk_buff *skb)
{
    struct nlmsghdr *nlh = nlmsg_hdr(skb);
    struct nlattr *vendor[CHARDRV_VENDOR_MAX + 1];
    struct nlattr *nested[CHARDRV_NESTED_MAX + 1];
    int ret;

    ret = nla_parse(vendor, CHARDRV_VENDOR_MAX,
                    nlmsg_data(nlh), nlmsg_len(nlh),
                    chardrv_vendor_policy, NULL);
    if (ret) { /* ... */ return; }

    if (!vendor[CHARDRV_VENDOR_NESTED]) {
        pr_warn("%s[v4]: no NESTED attr\n", LOG_PFX);
        return;
    }
    ret = nla_parse_nested(nested, CHARDRV_NESTED_MAX,
                           vendor[CHARDRV_VENDOR_NESTED],
                           chardrv_nested_policy, NULL);
    if (ret) { /* ... */ return; }

    if (nested[CHARDRV_NESTED_KEY])
        pr_info("%s[v4]: nested.KEY = \"%s\"\n", ...);
    if (nested[CHARDRV_NESTED_VAL])
        pr_info("%s[v4]: nested.VAL = \"%s\"\n", ...);
}
```

**Двостадійний парсинг:**

1. `nla_parse(vendor, ...)` - парсимо зовнішній рівень. Очікуємо один атрибут-контейнер.
2. `vendor[CHARDRV_VENDOR_NESTED]` - отримуємо вказівник на контейнер.
3. `nla_parse_nested(nested, ...)` - спеціальна функція, що парсить **дані всередині** контейнера за окремою політикою.

Реальні Netlink-протоколи часто мають складну структуру. Наприклад, `nl80211` (WiFi):
- зовнішній атрибут "Інформація про BSS"
- всередині - "SSID", "BSSID", "Frequency", "Capabilities"
- деякі з них самі є nested (наприклад "IEs" з вкладеними елементами)

Nested-структура дозволяє організовувати логічно пов'язані дані в групи.

### 3.6. Init / Exit

```c
static struct netlink_kernel_cfg cfg_v1 = { .input = nl_v1_recv };
static struct netlink_kernel_cfg cfg_v2 = { .input = nl_v2_recv };
static struct netlink_kernel_cfg cfg_v3 = { .input = nl_v3_recv };
static struct netlink_kernel_cfg cfg_v4 = { .input = nl_v4_recv };

int chardrv_netlink_init(void)
{
    nl_v1 = netlink_kernel_create(&init_net, NETLINK_CHARDRV_V1, &cfg_v1);
    nl_v2 = netlink_kernel_create(&init_net, NETLINK_CHARDRV_V2, &cfg_v2);
    nl_v3 = netlink_kernel_create(&init_net, NETLINK_CHARDRV_V3, &cfg_v3);
    nl_v4 = netlink_kernel_create(&init_net, NETLINK_CHARDRV_V4, &cfg_v4);

    if (!nl_v1 || !nl_v2 || !nl_v3 || !nl_v4) {
        chardrv_netlink_exit();
        return -ENOMEM;
    }
    pr_info("%s: netlink V1-V4 sockets created\n", LOG_PFX);
    return 0;
}
```

`netlink_kernel_create(net, protocol, cfg)` створює kernel-side сокет:
- `&init_net` - мережевий namespace (для контейнерів). `init_net` = глобальний.
- `NETLINK_CHARDRV_VN` - номер нашого протоколу
- `&cfg_vN` - конфігурація з callback'ом `.input` (викликається при отриманні повідомлення)

Якщо хоч один сокет не створився - викликаємо exit для відкату.

```c
void chardrv_netlink_exit(void)
{
    if (nl_v1) { netlink_kernel_release(nl_v1); nl_v1 = NULL; }
    if (nl_v2) { netlink_kernel_release(nl_v2); nl_v2 = NULL; }
    if (nl_v3) { netlink_kernel_release(nl_v3); nl_v3 = NULL; }
    if (nl_v4) { netlink_kernel_release(nl_v4); nl_v4 = NULL; }
    pr_info("%s: netlink sockets released\n", LOG_PFX);
}
```

`netlink_kernel_release` звільняє сокет. Перевірка на NULL потрібна, бо exit може бути викликаний з init при частковій помилці (один сокет створений, інший - ні).

---

## Файл 4: Userspace-утиліти

### `netlink_v1.c` - простий echo

```c
int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_CHARDRV_V1);
struct sockaddr_nl src = { .nl_family = AF_NETLINK, .nl_pid = getpid() };
bind(sock, (struct sockaddr*)&src, sizeof(src));
```

Створюємо Netlink-сокет:
- `AF_NETLINK` - сімейство адрес для Netlink (на відміну від `AF_INET` для TCP/IP)
- `SOCK_RAW` - сирий тип сокета
- `NETLINK_CHARDRV_V1` - наш протокол

`bind` - прив'язуємо локальну адресу. `nl_pid = getpid()` - стандарт для userspace, щоб ядро могло відповідати саме цьому процесу.

```c
const char *msg = argc > 1 ? argv[1] : "Hello from userspace V1";
int msg_len = strlen(msg) + 1;
char buf[NLMSG_SPACE(128)] = {0};
struct nlmsghdr *nlh = (struct nlmsghdr*)buf;
nlh->nlmsg_len = NLMSG_SPACE(msg_len);
nlh->nlmsg_pid = getpid();
strcpy(NLMSG_DATA(nlh), msg);
```

Формуємо повідомлення:
- `NLMSG_SPACE(n)` - простір для `nlmsghdr` + n байтів даних з вирівнюванням
- `nlh->nlmsg_len` - повна довжина повідомлення
- `nlh->nlmsg_pid` - наш PID (для ідентифікації)
- `NLMSG_DATA(nlh)` - макрос, що вказує на payload після заголовка

```c
struct sockaddr_nl dst = { .nl_family = AF_NETLINK, .nl_pid = 0 };
sendto(sock, nlh, nlh->nlmsg_len, 0, (struct sockaddr*)&dst, sizeof(dst));

recv(sock, buf, sizeof(buf), 0);
printf("[v1] reply: %s\n", (char *)NLMSG_DATA(nlh));
```

`dst.nl_pid = 0` - спеціальне значення "ядро". Тобто повідомлення йде в kernel-space.

`recv` чекає на echo-відповідь від ядра і друкує її.

### `netlink_v2.c` - атрибути

```c
#define NLA_ALIGN4(len) (((len) + 3) & ~3)

static void put_attr(char *buf, int *off, int type, const void *data, int len) {
    struct nlattr *a = (struct nlattr *)(buf + *off);
    a->nla_type = type;
    a->nla_len = 4 + len;
    memcpy(buf + *off + 4, data, len);
    *off += NLA_ALIGN4(a->nla_len);
}
```

**Helper для побудови атрибута:**
- `struct nlattr` має 4-байтовий заголовок (тип + довжина) перед даними
- `NLA_ALIGN4` округлює довжину вгору до кратного 4 (вирівнювання)
- `*off` - поточне зміщення в буфері; функція оновлює його

```c
char buf[512] = {0};
struct nlmsghdr *nlh = (struct nlmsghdr*)buf;
int off = NLMSG_HDRLEN;  /* пропускаємо місце для nlmsghdr */

const char *name = "RenatTOP";
put_attr(buf, &off, CHARDRV_ATTR_NAME, name, strlen(name) + 1);
unsigned int val = 3;
put_attr(buf, &off, CHARDRV_ATTR_INT, &val, sizeof(val));

nlh->nlmsg_len = off;
nlh->nlmsg_pid = getpid();
```

Будуємо повідомлення з двох атрибутів. `+1` до strlen - для null-термінатора (важливо для `NLA_STRING`).

### `netlink_v3.c` - для policy

Майже ідентичний V2, але з двома рядковими атрибутами замість рядка+числа. Це навмисно - ядро парсить через nla_policy і **валідує довжину**: якщо передати рядок довший за 64 байти, ядро відхилить повідомлення.

Підтримує аргументи командного рядка для тестування різних значень:
```c
const char *name  = argc > 1 ? argv[1] : "RenatTOP";
const char *value = argc > 2 ? argv[2] : "DK-51mp";
```

### `netlink_v4.c` - nested

```c
char nested_payload[256] = {0};
int npos = 0;
npos += put_attr_at(nested_payload + npos, CHARDRV_NESTED_KEY,
                    key, strlen(key) + 1);
npos += put_attr_at(nested_payload + npos, CHARDRV_NESTED_VAL,
                    val, strlen(val) + 1);
```

**Будуємо внутрішні атрибути окремо** в тимчасовому буфері. Їх payload - два TLV-записи з KEY та VAL.

```c
struct nlattr *outer = (struct nlattr *)(buf + msg_off);
outer->nla_type = CHARDRV_VENDOR_NESTED | (1 << 15); /* NLA_F_NESTED */
outer->nla_len  = 4 + npos;
memcpy(buf + msg_off + 4, nested_payload, npos);
msg_off += NLA_ALIGN4(outer->nla_len);
```

**Загортаємо** в зовнішній атрибут. Прапорець `NLA_F_NESTED` (біт 15 у `nla_type`) каже ядру що цей атрибут - контейнер, його `nla_data` містить **інші атрибути**, а не сирі дані.

Структура повідомлення:
```
[nlmsghdr]
  [nlattr type=VENDOR_NESTED|NLA_F_NESTED, len=...]
    [nlattr type=NESTED_KEY, len=8] "student\0"
    [nlattr type=NESTED_VAL, len=6] "Renat\0"
```

### `nmap_test.c` - mmap

```c
int main(void) {
    int fd = open("/dev/chardrv_lab3", O_RDWR);
    char *p = mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    printf("mmap content: %s\n", p);
    strcpy(p, "Modified from userspace!\n");
    munmap(p, 4096);
    close(fd);
    return 0;
}
```

1. `open` файлу пристрою
2. `mmap(NULL, 4096, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0)`:
   - `NULL` - нехай ядро обере вільну адресу
   - `4096` - одна сторінка
   - `PROT_READ|PROT_WRITE` - дозволи на читання+запис
   - `MAP_SHARED` - зміни видимі іншим (без цього зміни були б приватними)
   - `fd, 0` - файл і зміщення в ньому
3. Повертається вказівник `p`, що **прямо відображає kernel-буфер**
4. `printf("%s", p)` - читаємо як звичайну пам'ять. **Жодних system calls!**
5. `strcpy(p, ...)` - пишемо. Знову без syscall - пряма модифікація kernel-пам'яті.
6. `munmap` - звільняємо відображення.

**Ключ:** після виходу програми зміни **залишаються** в kernel-пам'яті, бо записувались туди напряму. Наступний запуск побачить їх.

### `iouring_test.c` - io_uring

```c
struct io_uring ring;
io_uring_queue_init(8, &ring, 0);
```

**Створюємо io_uring** - структуру з двома кільцевими чергами:
- **Submission Queue (SQ)** - userspace кладе сюди запити на I/O
- **Completion Queue (CQ)** - ядро кладе сюди результати

`8` - глибина черги (8 одночасних запитів максимум). `&ring` - структура з вказівниками на черги.

```c
int fd = open("/dev/chardrv_lab3", O_RDWR);
char wbuf[64] = "async write from io_uring\n";
char rbuf[64] = {0};
```

Стандартний `open` нашого файлу пристрою. Буфери для запису/читання.

```c
struct io_uring_sqe *sqe = io_uring_get_sqe(&ring);
io_uring_prep_write(sqe, fd, wbuf, strlen(wbuf), 0);
io_uring_submit(&ring);
```

1. `io_uring_get_sqe` - отримуємо вільний слот у submission queue
2. `io_uring_prep_write` - заповнюємо параметри: file, buffer, length, offset. Як `pwrite`.
3. `io_uring_submit` - кажемо ядру "обробляй накопичені запити". Один syscall на N запитів.

```c
struct io_uring_cqe *cqe;
io_uring_wait_cqe(&ring, &cqe);
printf("write completed: %d bytes\n", cqe->res);
io_uring_cqe_seen(&ring, cqe);
```

1. `io_uring_wait_cqe` - блокуємо до завершення хоча б одного запиту. Можна `io_uring_peek_cqe` для неблокувального варіанту.
2. `cqe->res` - результат (як `errno` або кількість байтів).
3. `io_uring_cqe_seen` - повідомляємо ядру що ми обробили цей completion (просуваємо хвіст черги).

io_uring швидший за classic read/write При багатьох операціях класика робить N системних викликів. io_uring - 1 syscall (`io_uring_submit`) для N операцій. Плюс kernel polling mode може взагалі прибрати syscalls.

io_uring викликає `chardrv_read`/`chardrv_write` як завжди просто з worker thread. Драйвер навіть не знає, що його викликають з io_uring.

---
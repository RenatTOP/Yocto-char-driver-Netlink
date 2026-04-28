#ifndef CHARDRV_NETLINK_H
#define CHARDRV_NETLINK_H

/* === Netlink protocol numbers === */
#define NETLINK_CHARDRV_V1  28  /* простий */
#define NETLINK_CHARDRV_V2  29  /* attr + iterator */
#define NETLINK_CHARDRV_V3  30  /* policy + 2 strings */
#define NETLINK_CHARDRV_V4  31  /* nested під vendor */

/* === V2/V3 атрибути === */
enum {
    CHARDRV_ATTR_UNSPEC,
    CHARDRV_ATTR_NAME,       /* NLA_STRING */
    CHARDRV_ATTR_VALUE,      /* NLA_STRING */
    CHARDRV_ATTR_INT,        /* NLA_U32 */
    __CHARDRV_ATTR_MAX,
};
#define CHARDRV_ATTR_MAX (__CHARDRV_ATTR_MAX - 1)

/* === V4 vendor atributes === */
enum {
    CHARDRV_VENDOR_UNSPEC,
    CHARDRV_VENDOR_NESTED,   /* NLA_NESTED */
    __CHARDRV_VENDOR_MAX,
};
#define CHARDRV_VENDOR_MAX (__CHARDRV_VENDOR_MAX - 1)

/* === Вкладені у NESTED === */
enum {
    CHARDRV_NESTED_UNSPEC,
    CHARDRV_NESTED_KEY,
    CHARDRV_NESTED_VAL,
    __CHARDRV_NESTED_MAX,
};
#define CHARDRV_NESTED_MAX (__CHARDRV_NESTED_MAX - 1)

/* === Прототипи функцій netlink (тільки для kernel-side) === */
#ifdef __KERNEL__
int  chardrv_netlink_init(void);
void chardrv_netlink_exit(void);
#endif

#endif /* CHARDRV_NETLINK_H */

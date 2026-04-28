#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include "chardrv_netlink.h"

#define NLA_ALIGN4(len) (((len) + 3) & ~3)

/* Записати атрибут у буфер, повернути скільки байт витрачено */
static int put_attr_at(char *buf, int type, const void *data, int len)
{
    struct nlattr *a = (struct nlattr *)buf;
    a->nla_type = type;
    a->nla_len  = 4 + len;
    memcpy(buf + 4, data, len);
    return NLA_ALIGN4(a->nla_len);
}

int main(int argc, char **argv)
{
    const char *key = argc > 1 ? argv[1] : "student";
    const char *val = argc > 2 ? argv[2] : "Renat";

    int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_CHARDRV_V4);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_nl src = { .nl_family = AF_NETLINK, .nl_pid = getpid() };
    if (bind(sock, (struct sockaddr *)&src, sizeof(src)) < 0) {
        perror("bind"); close(sock); return 1;
    }

    char buf[512] = {0};
    struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
    int msg_off = NLMSG_HDRLEN;

    /* -------- Будуємо nested payload у тимчасовому буфері -------- */
    char nested_payload[256] = {0};
    int npos = 0;
    npos += put_attr_at(nested_payload + npos, CHARDRV_NESTED_KEY,
                        key, strlen(key) + 1);
    npos += put_attr_at(nested_payload + npos, CHARDRV_NESTED_VAL,
                        val, strlen(val) + 1);

    /* -------- Загортаємо в CHARDRV_VENDOR_NESTED -------- */
    struct nlattr *outer = (struct nlattr *)(buf + msg_off);
    outer->nla_type = CHARDRV_VENDOR_NESTED | (1 << 15); /* NLA_F_NESTED */
    outer->nla_len  = 4 + npos;
    memcpy(buf + msg_off + 4, nested_payload, npos);
    msg_off += NLA_ALIGN4(outer->nla_len);

    nlh->nlmsg_len   = msg_off;
    nlh->nlmsg_pid   = getpid();
    nlh->nlmsg_type  = 1;
    nlh->nlmsg_flags = 0;

    struct sockaddr_nl dst = { .nl_family = AF_NETLINK, .nl_pid = 0 };
    ssize_t sent = sendto(sock, nlh, nlh->nlmsg_len, 0,
                          (struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0) { perror("sendto"); close(sock); return 1; }

    printf("[v4] sent %zd bytes: nested(KEY=\"%s\", VAL=\"%s\")\n",
           sent, key, val);
    printf("[v4] check dmesg for kernel parse results\n");
    close(sock);
    return 0;
}

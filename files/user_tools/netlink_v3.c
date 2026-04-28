#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include "chardrv_netlink.h"

#define NLA_ALIGN4(len) (((len) + 3) & ~3)

static void put_attr(char *buf, int *off, int type, const void *data, int len)
{
    struct nlattr *a = (struct nlattr *)(buf + *off);
    a->nla_type = type;
    a->nla_len  = 4 + len;
    memcpy(buf + *off + 4, data, len);
    *off += NLA_ALIGN4(a->nla_len);
}

int main(int argc, char **argv)
{
    const char *name  = argc > 1 ? argv[1] : "RenatTOP";
    const char *value = argc > 2 ? argv[2] : "DK-51mp";

    int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_CHARDRV_V3);
    if (sock < 0) { perror("socket"); return 1; }

    struct sockaddr_nl src = { .nl_family = AF_NETLINK, .nl_pid = getpid() };
    if (bind(sock, (struct sockaddr *)&src, sizeof(src)) < 0) {
        perror("bind"); close(sock); return 1;
    }

    char buf[512] = {0};
    struct nlmsghdr *nlh = (struct nlmsghdr *)buf;
    int off = NLMSG_HDRLEN;

    /* Два рядкових атрибути — ядро розпарсить через nla_policy */
    put_attr(buf, &off, CHARDRV_ATTR_NAME,  name,  strlen(name)  + 1);
    put_attr(buf, &off, CHARDRV_ATTR_VALUE, value, strlen(value) + 1);

    nlh->nlmsg_len   = off;
    nlh->nlmsg_pid   = getpid();
    nlh->nlmsg_type  = 1;
    nlh->nlmsg_flags = 0;

    struct sockaddr_nl dst = { .nl_family = AF_NETLINK, .nl_pid = 0 };
    ssize_t sent = sendto(sock, nlh, nlh->nlmsg_len, 0,
                          (struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0) { perror("sendto"); close(sock); return 1; }

    printf("[v3] sent %zd bytes: NAME=\"%s\" VALUE=\"%s\"\n", sent, name, value);
    printf("[v3] check dmesg for kernel parse results\n");
    close(sock);
    return 0;
}

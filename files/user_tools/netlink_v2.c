#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <linux/genetlink.h>
#include "chardrv_netlink.h"

#define NLA_ALIGN4(len) (((len) + 3) & ~3)

static void put_attr(char *buf, int *off, int type, const void *data, int len) {
    struct nlattr *a = (struct nlattr *)(buf + *off);
    a->nla_type = type;
    a->nla_len = 4 + len;
    memcpy(buf + *off + 4, data, len);
    *off += NLA_ALIGN4(a->nla_len);
}

int main(void) {
    int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_CHARDRV_V2);
    struct sockaddr_nl src = { .nl_family = AF_NETLINK, .nl_pid = getpid() };
    bind(sock, (struct sockaddr*)&src, sizeof(src));

    char buf[512] = {0};
    struct nlmsghdr *nlh = (struct nlmsghdr*)buf;
    int off = NLMSG_HDRLEN;

    const char *name = "RenatTOP";
    put_attr(buf, &off, CHARDRV_ATTR_NAME, name, strlen(name) + 1);
    unsigned int val = 3;
    put_attr(buf, &off, CHARDRV_ATTR_INT, &val, sizeof(val));

    nlh->nlmsg_len = off;
    nlh->nlmsg_pid = getpid();
    struct sockaddr_nl dst = { .nl_family = AF_NETLINK };
    sendto(sock, nlh, nlh->nlmsg_len, 0, (struct sockaddr*)&dst, sizeof(dst));
    printf("[v2] sent attrs: NAME='%s' INT=%u\n", name, val);
    close(sock);
    return 0;
}

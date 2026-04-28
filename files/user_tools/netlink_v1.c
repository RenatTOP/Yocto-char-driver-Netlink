#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include "chardrv_netlink.h"

int main(int argc, char **argv) {
    int sock = socket(AF_NETLINK, SOCK_RAW, NETLINK_CHARDRV_V1);
    struct sockaddr_nl src = { .nl_family = AF_NETLINK, .nl_pid = getpid() };
    bind(sock, (struct sockaddr*)&src, sizeof(src));

    const char *msg = argc > 1 ? argv[1] : "Hello from userspace V1";
    int msg_len = strlen(msg) + 1;
    char buf[NLMSG_SPACE(128)] = {0};
    struct nlmsghdr *nlh = (struct nlmsghdr*)buf;
    nlh->nlmsg_len = NLMSG_SPACE(msg_len);
    nlh->nlmsg_pid = getpid();
    strcpy(NLMSG_DATA(nlh), msg);

    struct sockaddr_nl dst = { .nl_family = AF_NETLINK, .nl_pid = 0 };
    sendto(sock, nlh, nlh->nlmsg_len, 0, (struct sockaddr*)&dst, sizeof(dst));

    /* приймаємо echo */
    recv(sock, buf, sizeof(buf), 0);
    printf("[v1] reply: %s\n", (char *)NLMSG_DATA(nlh));
    close(sock);
    return 0;
}

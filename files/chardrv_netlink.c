#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/skbuff.h>
#include <linux/netlink.h>
#include <net/sock.h>
#include <net/netlink.h>

#include "chardrv_netlink.h"

#define LOG_PFX "chardrv_lab3"

static struct sock *nl_v1, *nl_v2, *nl_v3, *nl_v4;

/* ========== V1: echo ========== */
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

/* ========== V2: атрибути + ітератор ========== */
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

/* ========== V3: nla_policy для 2 рядків ========== */
static const struct nla_policy chardrv_v3_policy[CHARDRV_ATTR_MAX + 1] = {
    [CHARDRV_ATTR_NAME]  = { .type = NLA_STRING, .len = 64 },
    [CHARDRV_ATTR_VALUE] = { .type = NLA_STRING, .len = 64 },
};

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

/* ========== V4: nested attributes ========== */
static const struct nla_policy chardrv_nested_policy[CHARDRV_NESTED_MAX + 1] = {
    [CHARDRV_NESTED_KEY] = { .type = NLA_STRING, .len = 32 },
    [CHARDRV_NESTED_VAL] = { .type = NLA_STRING, .len = 64 },
};
static const struct nla_policy chardrv_vendor_policy[CHARDRV_VENDOR_MAX + 1] = {
    [CHARDRV_VENDOR_NESTED] = { .type = NLA_NESTED },
};

static void nl_v4_recv(struct sk_buff *skb)
{
    struct nlmsghdr *nlh = nlmsg_hdr(skb);
    struct nlattr *vendor[CHARDRV_VENDOR_MAX + 1];
    struct nlattr *nested[CHARDRV_NESTED_MAX + 1];
    int ret;

    ret = nla_parse(vendor, CHARDRV_VENDOR_MAX,
                    nlmsg_data(nlh), nlmsg_len(nlh),
                    chardrv_vendor_policy, NULL);
    if (ret) {
        pr_err("%s[v4]: outer parse failed\n", LOG_PFX);
        return;
    }
    if (!vendor[CHARDRV_VENDOR_NESTED]) {
        pr_warn("%s[v4]: no NESTED attr\n", LOG_PFX);
        return;
    }
    ret = nla_parse_nested(nested, CHARDRV_NESTED_MAX,
                           vendor[CHARDRV_VENDOR_NESTED],
                           chardrv_nested_policy, NULL);
    if (ret) {
        pr_err("%s[v4]: nested parse failed\n", LOG_PFX);
        return;
    }
    if (nested[CHARDRV_NESTED_KEY])
        pr_info("%s[v4]: nested.KEY = \"%s\"\n",
                LOG_PFX, (char *)nla_data(nested[CHARDRV_NESTED_KEY]));
    if (nested[CHARDRV_NESTED_VAL])
        pr_info("%s[v4]: nested.VAL = \"%s\"\n",
                LOG_PFX, (char *)nla_data(nested[CHARDRV_NESTED_VAL]));
}

/* ========== Init / Exit для netlink-частини ========== */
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

void chardrv_netlink_exit(void)
{
    if (nl_v1) { netlink_kernel_release(nl_v1); nl_v1 = NULL; }
    if (nl_v2) { netlink_kernel_release(nl_v2); nl_v2 = NULL; }
    if (nl_v3) { netlink_kernel_release(nl_v3); nl_v3 = NULL; }
    if (nl_v4) { netlink_kernel_release(nl_v4); nl_v4 = NULL; }
    pr_info("%s: netlink sockets released\n", LOG_PFX);
}

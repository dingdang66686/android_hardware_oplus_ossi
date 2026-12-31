// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <linux/thermal.h>
#include <netlink/genl/ctrl.h>
#include <netlink/genl/genl.h>
#include <netlink/msg.h>

namespace ossi {
inline nl_sock* watch(int (*receive)(nl_msg*, void*), void* ctx) {
    auto* sk = nl_socket_alloc();
    if (!sk) return nullptr;
    int group = genl_connect(sk) < 0 ? -1 :
        genl_ctrl_resolve_grp(sk, THERMAL_GENL_FAMILY_NAME, THERMAL_GENL_EVENT_GROUP_NAME);
    nl_socket_disable_seq_check(sk);
    if (group < 0 || nl_socket_add_membership(sk, group) < 0 ||
        nl_socket_modify_cb(sk, NL_CB_VALID, NL_CB_CUSTOM, receive, ctx) < 0) {
        nl_socket_free(sk);
        return nullptr;
    }
    return sk;
}
}  // namespace ossi

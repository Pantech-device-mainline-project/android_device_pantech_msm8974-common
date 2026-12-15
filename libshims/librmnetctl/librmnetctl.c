/*
 * Copyright (C) 2026 The LineageOS Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include <stdlib.h>

/* The results of librmnetctl */
#define RMNETCTL_SUCCESS 0
#define RMNETCTL_LIB_ERR 1

struct rmnetctl_hndl {
    int unused;
};

int rmnetctl_init(struct rmnetctl_hndl** hndl, uint16_t* error_code) {
    if (!hndl || !error_code) return RMNETCTL_LIB_ERR;

    *hndl = calloc(1, sizeof(**hndl));
    if (!*hndl) return RMNETCTL_LIB_ERR;

    *error_code = 0;
    return RMNETCTL_SUCCESS;
}

void rmnetctl_cleanup(struct rmnetctl_hndl* hndl) {
    free(hndl);
}

/*
 * There is no rmnet_data driver to talk to. The callers pass error_code as
 * their last argument, in different positions; none of them is touched.
 */
#define RMNETCTL_NO_DRIVER(name)     \
    int name(void) {                 \
        return RMNETCTL_LIB_ERR;     \
    }

RMNETCTL_NO_DRIVER(rmnet_associate_network_device)
RMNETCTL_NO_DRIVER(rmnet_get_link_egress_data_format)
RMNETCTL_NO_DRIVER(rmnet_set_link_egress_data_format)
RMNETCTL_NO_DRIVER(rmnet_get_link_ingress_data_format_tailspace)
RMNETCTL_NO_DRIVER(rmnet_set_link_ingress_data_format_tailspace)
RMNETCTL_NO_DRIVER(rmnet_set_logical_ep_config)
RMNETCTL_NO_DRIVER(rmnet_unset_logical_ep_config)
RMNETCTL_NO_DRIVER(rmnet_get_logical_ep_config)
RMNETCTL_NO_DRIVER(rmnet_new_vnd)
RMNETCTL_NO_DRIVER(rmnet_new_vnd_prefix)
RMNETCTL_NO_DRIVER(rmnet_free_vnd)
RMNETCTL_NO_DRIVER(rmnet_get_vnd_name)
RMNETCTL_NO_DRIVER(rmnet_add_del_vnd_tc_flow)

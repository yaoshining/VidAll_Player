/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <errno.h>

#include "ohcodec_smb_runtime.h"

/* Keep the versioned bootstrap entry point for existing Player builds.
 * There is no SMB protocol in this profile, so do not touch the paths. */
int ohcodec_smb_runtime_configure_v1(const struct ohcodec_smb_runtime_v1 *config)
{
    if (!config || config->struct_size < sizeof(*config)) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

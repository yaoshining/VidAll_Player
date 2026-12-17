#ifndef OHCODEC_SMB_RUNTIME_H
#define OHCODEC_SMB_RUNTIME_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
struct ohcodec_smb_runtime_v1 {
    size_t struct_size;
    const char *config_file, *state_root, *cache_root, *resource_root;
};
/* ABI compatibility only: validates struct_size but ignores the paths.
 * No SMB protocol is available in this FFmpeg build. */
int ohcodec_smb_runtime_configure_v1(const struct ohcodec_smb_runtime_v1 *);
#ifdef __cplusplus
}
#endif
#endif

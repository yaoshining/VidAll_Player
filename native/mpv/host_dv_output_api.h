#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct mpv_handle;
#define MPV_HOST_DV_OUTPUT_ABI_VERSION 0x00010000u
enum mpv_host_dv_output_flags {
    MPV_HOST_DV_RPU_APPLIED = 1u << 0,
    MPV_HOST_DV_EL_ATTACHED = 1u << 1,
    MPV_HOST_DV_FEL_APPLIED = 1u << 2,
    MPV_HOST_DV_EL_RESIDUAL_INACTIVE = 1u << 3
};
enum mpv_host_dv_output_range {
    MPV_HOST_DV_RANGE_UNKNOWN = 0,
    MPV_HOST_DV_RANGE_SDR = 1,
    MPV_HOST_DV_RANGE_HDR10 = 2,
    MPV_HOST_DV_RANGE_HLG = 3
};
// Signals from a successful current submitted render; never panel feedback.
typedef struct mpv_host_dv_output_record {
    uint32_t size, abi_version;
    uint64_t session_id, load_generation, surface_generation;
    uint64_t observation_epoch, submit_serial;
    uint32_t flags, output_range;
} mpv_host_dv_output_record;
__attribute__((visibility("default"))) int mpv_host_dv_output_snapshot_v1(struct mpv_handle *, mpv_host_dv_output_record *);
#ifdef __cplusplus
}
#endif

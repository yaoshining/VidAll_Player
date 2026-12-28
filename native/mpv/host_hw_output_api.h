#ifndef MPV_HOST_HW_OUTPUT_API_H
#define MPV_HOST_HW_OUTPUT_API_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MPV_HOST_HW_OUTPUT_ABI_VERSION 0x00010000u
struct mpv_handle;
enum mpv_host_hw_output_control {
    MPV_HOST_HW_ATTACH=1, MPV_HOST_HW_DETACH=2, MPV_HOST_HW_LOAD=3,
    MPV_HOST_HW_SEEK=4, MPV_HOST_HW_STOP=5, MPV_HOST_HW_RESIZE=6,
    MPV_HOST_HW_CLOSE=7,
};
enum mpv_host_hw_output_status {
    MPV_HOST_HW_UNKNOWN=0, MPV_HOST_HW_PENDING=1,
    MPV_HOST_HW_HARDWARE=2, MPV_HOST_HW_SOFTWARE=3,
};
typedef struct mpv_host_hw_output_record {
    uint32_t size, abi_version;
    uint64_t session_id, load_generation, surface_generation;
    uint64_t observation_epoch, submit_serial;
    uint32_t state, reserved;
} mpv_host_hw_output_record;
// Read-only snapshot + synchronous observation lifecycle control. Neither
// calls a platform graphics/codec operation or modifies playback policy.
// Caller provides live handle and exact HAR identity; returns MPV_ERROR_*.
__attribute__((visibility("default"))) int mpv_host_hw_output_control_v1(
    struct mpv_handle *, uint32_t control, uint64_t session, uint64_t load, uint64_t surface, uint64_t native_surface_id);
__attribute__((visibility("default"))) int mpv_host_hw_output_snapshot_v1(
    struct mpv_handle *, mpv_host_hw_output_record *);
#ifdef __cplusplus
}
#endif
#endif

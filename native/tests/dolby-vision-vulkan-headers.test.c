/* Host-only ABI declarations; no Vulkan API call, no runtime driver inference. */
#include <assert.h>
#include <string.h>
#include "video/out/vulkan/ohos_native_buffer_compat.h"

_Static_assert((unsigned) MP_OHOS_LEGACY_NATIVE_BUFFER_HANDLE_TYPE == 0x00002000u,
               "legacy native_buffer vendor ABI");
_Static_assert(VK_STRUCTURE_TYPE_NATIVE_BUFFER_PROPERTIES_OHOS == 1000452001,
               "external_memory sType ABI");
_Static_assert(VK_STRUCTURE_TYPE_IMPORT_NATIVE_BUFFER_INFO_OHOS == 1000452003,
               "external_memory import sType ABI");

int main(void)
{
    PFN_vkGetNativeBufferPropertiesOHOS get_props = 0;
    PFN_vkAcquireImageOHOS acquire = 0;
    PFN_vkQueueSignalReleaseImageOHOS release = 0;
    assert(!get_props && !acquire && !release);
    assert(strcmp(VK_OHOS_EXTERNAL_MEMORY_EXTENSION_NAME, "VK_OHOS_external_memory") == 0);
    assert(strcmp(VK_OHOS_NATIVE_BUFFER_EXTENSION_NAME, "VK_OHOS_native_buffer") == 0);
    return 0;
}

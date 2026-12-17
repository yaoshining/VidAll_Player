# 仅构建 Player 私有版本；名称和导出均不与 VidAll 的 SMB/HTTP 代理共用。
set(SMB_ROOT "${CMAKE_CURRENT_LIST_DIR}")
set(SMB_ARCHIVE "${SMB_ROOT}/libsmb2-7.0.0.tar.gz")
file(SHA256 "${SMB_ARCHIVE}" SMB_DIGEST)
if(NOT SMB_DIGEST STREQUAL "d9ae780c4ec17ecdc58cdca69ee37c690fdb9a22e630da9394162a617d254cec")
  message(FATAL_ERROR "libsmb2 源码归档不匹配")
endif()
set(SMB_SOURCE_DIR "${CMAKE_CURRENT_BINARY_DIR}/vendor-${SMB_DIGEST}")
file(MAKE_DIRECTORY "${SMB_SOURCE_DIR}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${SMB_ARCHIVE}"
  WORKING_DIRECTORY "${SMB_SOURCE_DIR}" RESULT_VARIABLE SMB_EXTRACT)
if(NOT SMB_EXTRACT EQUAL 0)
  message(FATAL_ERROR "无法解包 libsmb2 源码")
endif()
set(BUILD_SHARED_LIBS ON CACHE BOOL "构建可独立替换的 LGPL 库" FORCE)
foreach(feature EXAMPLES UTILS LIBKRB5 GSSAPI LIBDCERPC LIBQUIC RDMA OPENSSL)
  set(ENABLE_${feature} OFF CACHE BOOL "Player 不引入 SMB 扩展依赖" FORCE)
endforeach()
add_subdirectory("${SMB_SOURCE_DIR}/libsmb2" "${CMAKE_CURRENT_BINARY_DIR}/vidall-smb2")
set_target_properties(smb2 PROPERTIES OUTPUT_NAME vidall_player_smb2 C_VISIBILITY_PRESET default)
set_property(TARGET smb2 PROPERTY VERSION)
set_property(TARGET smb2 PROPERTY SOVERSION)

# OHOS 动态加载器可能先看到宿主的 libsmb2。前缀重命名所有导出的调用，
# 其余上游符号只在本 ELF 可见，因此无需依赖全局装载顺序或 ELF 符号版本。
set(SMB_PRIVATE_API init_context destroy_context set_authentication set_security_mode set_user set_password
  set_domain connect_share_async open_async fstat_async get_max_read_size pread_async close_async
  get_fds which_events service_fd)
foreach(symbol IN LISTS SMB_PRIVATE_API)
  target_compile_definitions(smb2 INTERFACE smb2_${symbol}=vidall_smb2_${symbol})
  target_compile_definitions(smb2 PRIVATE smb2_${symbol}=vidall_smb2_${symbol})
endforeach()
# 默认可见性加白名单导出：不扩大宿主可见 ABI。
set(SMB_EXPORT_MAP "${CMAKE_CURRENT_BINARY_DIR}/vidall-player-smb2.map")
file(WRITE "${SMB_EXPORT_MAP}" "{ global: vidall_smb2_*; local: *; };\n")
set_property(TARGET smb2 APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--version-script,${SMB_EXPORT_MAP}")
set_property(TARGET smb2 APPEND PROPERTY LINK_DEPENDS "${SMB_EXPORT_MAP}")

set(_cogitor_fs_srcs
    "../../../../src/fs/sd_card.cpp")
set(_cogitor_fs_incs "")
set(_cogitor_fs_defs "")

# Filesystem source locations remain CMake cache vars, not Kconfig values.
set(COGITOR_FS_SPIFFS_DIR "$ENV{IDF_PATH}/components/spiffs/spiffs/src"
    CACHE PATH "SPIFFS source directory containing spiffs_nucleus.c")
set(COGITOR_FS_LITTLEFS_DIR "" CACHE PATH
    "littlefs source directory containing lfs.c")

if(CONFIG_COGITOR_FS_LITTLEFS)
    if(NOT COGITOR_FS_LITTLEFS_DIR OR NOT EXISTS "${COGITOR_FS_LITTLEFS_DIR}/lfs.c" OR NOT EXISTS "${COGITOR_FS_LITTLEFS_DIR}/lfs_util.c")
        message(FATAL_ERROR "COGITOR_FS_LITTLEFS_DIR must point to the upstream littlefs directory containing lfs.c and lfs_util.c")
    endif()
    list(APPEND _cogitor_fs_srcs
        "../../../../src/fs/littlefs_volume.cpp"
        "${COGITOR_FS_LITTLEFS_DIR}/lfs.c"
        "${COGITOR_FS_LITTLEFS_DIR}/lfs_util.c")
    list(APPEND _cogitor_fs_incs "${COGITOR_FS_LITTLEFS_DIR}")
    list(APPEND _cogitor_fs_defs
        COGITOR_FS_HAVE_LITTLEFS=1
        LFS_NO_MALLOC LFS_NO_ASSERT LFS_NO_DEBUG LFS_NO_WARN LFS_NO_ERROR)
endif()

if(CONFIG_COGITOR_FS_SPIFFS)
    if(NOT COGITOR_FS_SPIFFS_DIR OR NOT EXISTS "${COGITOR_FS_SPIFFS_DIR}/spiffs_nucleus.c")
        message(FATAL_ERROR "COGITOR_FS_SPIFFS_DIR must point to the upstream SPIFFS src directory containing spiffs_nucleus.c")
    endif()
    list(APPEND _cogitor_fs_srcs
        "../../../../src/fs/spiffs_volume.cpp"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_cache.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_check.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_gc.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_hydrogen.c"
        "${COGITOR_FS_SPIFFS_DIR}/spiffs_nucleus.c")
    list(APPEND _cogitor_fs_incs
        "${CMAKE_CURRENT_LIST_DIR}/../../../../src/fs/spiffs_config"
        "${COGITOR_FS_SPIFFS_DIR}")
    list(APPEND _cogitor_fs_defs COGITOR_FS_HAVE_SPIFFS=1)
endif()

idf_component_register(
    SRCS ${_cogitor_fs_srcs}
    INCLUDE_DIRS "../../../../include" ${_cogitor_fs_incs}
    REQUIRES cogitor-core
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
if(_cogitor_fs_defs)
    target_compile_definitions(${COMPONENT_LIB} PUBLIC ${_cogitor_fs_defs})
endif()

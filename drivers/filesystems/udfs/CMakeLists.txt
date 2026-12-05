
include_directories(Include)

list(APPEND SOURCE
    udf_info/alloc.c
    udf_info/dirtree.c
    udf_info/extent.c
    udf_info/mount.c
    udf_info/physical.c
    udf_info/recovery_core.c
    udf_info/remap.c
    udf_info/udf_info.c
    cachesup.c
    cleanup.c
    cow.c
    close.c
    create.c
    devctrl.c
    deviosup.c
    dirappend.c
    metabatch.c
    udf_info/fe_batch.c
    dirctrl.c
    fastio.c
    fileinfo.c
    flush.c
    fsctrl.c
    fspdisp.c
    lockctrl.c
    misc.c
    namesup.c
    prefxsup.c
    pnp.c
    recovery_mount.c
    read.c
    resrcsup.c
    secursup.c
    shutdown.c
    sys_spec.c
    udf_dbg.c
    udfinit.c
    verfysup.c
    volinfo.c
    workque.c
    write.c
    strucsup.c
    filobsup.c
    udfdata.c
    udffs.h
)

add_library(udfs MODULE ${SOURCE} udffs.rc)

target_compile_definitions(udfs PRIVATE _CRT_NON_CONFORMING_SWPRINTFS)

option(UDFS_EXPERIMENTAL_FAST_READ "Enable guarded FastFAT cached reads on read-only UDF volumes" OFF)
option(UDFS_EXPERIMENTAL_FAST_READ_WRITABLE "Extend guarded FastFAT cached reads to ordinary writable fixed media" OFF)
if(UDFS_EXPERIMENTAL_FAST_READ OR UDFS_EXPERIMENTAL_FAST_READ_WRITABLE)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_FAST_READ=1)
endif()

if(UDFS_EXPERIMENTAL_FAST_READ_WRITABLE)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_FAST_READ_WRITABLE=1)
endif()

option(UDFS_EXPERIMENTAL_FAST_WRITE "Enable guarded in-range FastFAT cached overwrites" OFF)
if(UDFS_EXPERIMENTAL_FAST_WRITE)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_FAST_WRITE=1)
endif()

option(UDFS_EXPERIMENTAL_ASYNC_MULTI_READ "Enable asynchronous aligned single-batch fragmented reads" OFF)
if(UDFS_EXPERIMENTAL_ASYNC_MULTI_READ)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_ASYNC_MULTI_READ=1)
endif()

option(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST "Enable passive-level async read verification repost" OFF)
if(UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_ASYNC_VERIFY_REPOST=1)
endif()

option(UDFS_EXPERIMENTAL_COW_PAGING_GATE "Enable nonblocking paging-write/COW transition admission" OFF)
if(UDFS_EXPERIMENTAL_COW_PAGING_GATE)
    target_compile_definitions(udfs PRIVATE UDFS_EXPERIMENTAL_COW_PAGING_GATE=1)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(udfs PRIVATE -Wno-unused-but-set-variable)
    target_compile_options(udfs PRIVATE -Werror)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(udfs PRIVATE -Wno-extern-c-compat -Wno-unused-value)
    target_compile_options(udfs PRIVATE -Wno-tautological-constant-out-of-range-compare)
    target_compile_options(udfs PRIVATE -Wno-tautological-unsigned-zero-compare -Wno-self-assign)
    target_compile_options(udfs PRIVATE -Wno-sometimes-uninitialized -Wno-parentheses-equality)
endif()

set_module_type(udfs kernelmodedriver)
target_link_libraries(udfs ${PSEH_LIB})
add_importlibs(udfs ntoskrnl hal)
add_pch(udfs udffs.h SOURCE)
add_cd_file(TARGET udfs DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_registry_inf(udfs_reg.inf)

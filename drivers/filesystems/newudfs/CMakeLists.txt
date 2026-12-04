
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
    cleanup.c
    cow.c
    close.c
    create.c
    devcntrl.c
    deviosup.c
    dirappend.c
    metabatch.c
    udf_info/fe_batch.c
    dircntrl.c
    fastio.c
    fileinfo.c
    flush.c
    fscntrl.c
    lockctrl.c
    misc.c
    namesup.c
    prefxsup.c
    pnp.c
    recovery_mount.c
    read.c
    secursup.c
    shutdown.c
    sys_spec.c
    udf_dbg.c
    udfinit.c
    unload.c
    verfysup.c
    volinfo.c
    write.c
    strucsup.c
    filobsup.c
    udfdata.c
    udffs.h
)

add_library(newudfs MODULE ${SOURCE} udffs.rc)

target_compile_definitions(newudfs PRIVATE _CRT_NON_CONFORMING_SWPRINTFS)

if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(newudfs PRIVATE -Wno-unused-but-set-variable)
    target_compile_options(newudfs PRIVATE -Werror)
endif()

if(CMAKE_C_COMPILER_ID STREQUAL "Clang")
    target_compile_options(newudfs PRIVATE -Wno-extern-c-compat -Wno-unused-value)
    target_compile_options(newudfs PRIVATE -Wno-tautological-constant-out-of-range-compare)
    target_compile_options(newudfs PRIVATE -Wno-tautological-unsigned-zero-compare -Wno-self-assign)
    target_compile_options(newudfs PRIVATE -Wno-sometimes-uninitialized -Wno-parentheses-equality)
endif()

set_module_type(newudfs kernelmodedriver)
target_link_libraries(newudfs ${PSEH_LIB})
add_importlibs(newudfs ntoskrnl hal)
add_pch(newudfs udffs.h SOURCE)
add_cd_file(TARGET newudfs DESTINATION reactos/system32/drivers NO_CAB FOR all)

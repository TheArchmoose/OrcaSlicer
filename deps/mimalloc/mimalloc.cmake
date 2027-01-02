# Only the static library with mimalloc's own functions: src/libslic3r/Memory.cpp puts it behind operator new.
orcaslicer_add_cmake_project(mimalloc
    URL https://github.com/microsoft/mimalloc/archive/refs/tags/v3.5.1.tar.gz
    URL_HASH SHA256=2602daad9b64b213a8835dee6fadda96d2081c0171bfcd3fb2db39bdc669d6b3
    CMAKE_ARGS
        -DMI_OVERRIDE=OFF
        -DMI_BUILD_SHARED=OFF
        -DMI_BUILD_OBJECT=OFF
        -DMI_BUILD_TESTS=OFF
        -DMI_INSTALL_TOPLEVEL=ON
        # Huge pages on Linux take up to a third more memory and do not make slicing faster.
        -DMI_ALLOW_THP=OFF
        # Its default on arm64 does not run on the processors before armv8.1, such as the one of a Raspberry Pi 4.
        -DMI_NO_OPT_ARCH=ON
)

if (MSVC)
    add_debug_dep(dep_mimalloc)
endif ()

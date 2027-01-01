# wgpu-native runs WebGPU over Direct3D 12, Vulkan and Metal. This takes the builds of it that wgpu-py packs into its wheels.
# OrcaSlicer loads the library at run time and uses the CPU without it, so a platform that is not listed here just goes without.
# An update needs the headers of the same wheel in deps_src/webgpu, and the Linux wheels in the Flatpak manifest.
set(_wgpu_url_Windows_x64 "https://files.pythonhosted.org/packages/c8/b0/92c91610b14158f53b2b4cb213ace4fd017fd87822c96c2ec46936709617/wgpu-0.33.0-py3-none-win_amd64.whl")
set(_wgpu_hash_Windows_x64 "8f17bd24115d74657234eacd5410d7cc1e6b6366ef9ff515e99d7463e17e8895")
set(_wgpu_url_Windows_arm64 "https://files.pythonhosted.org/packages/71/54/247867e00c3b8fe4798c9fd4e14a12a8ea6394133499b23a4614cecd8aea/wgpu-0.33.0-py3-none-win_arm64.whl")
set(_wgpu_hash_Windows_arm64 "a55c3747c5463ad99826debeb3f719608cc1414ee56df266609ee1a205b4299f")
set(_wgpu_url_Darwin_x64 "https://files.pythonhosted.org/packages/97/49/87ca16b45e79491803e19490566be4a56dd8667c389ee675ffe5a8de1273/wgpu-0.33.0-py3-none-macosx_10_9_x86_64.whl")
set(_wgpu_hash_Darwin_x64 "486896116cc2256b95614808b18052c81ab997f98dff5558446068a37f2404ea")
set(_wgpu_url_Darwin_arm64 "https://files.pythonhosted.org/packages/94/36/b5652fa7e44e33ac476b2a74a2236bbe69fd6d712056dc717db4ff28120a/wgpu-0.33.0-py3-none-macosx_11_0_arm64.whl")
set(_wgpu_hash_Darwin_arm64 "ab0e1da941ca6b7a06f3ff28863045d4ca2122d0b176eb81b0ed4503f2b7a4c1")
set(_wgpu_url_Linux_x64 "https://files.pythonhosted.org/packages/2b/c6/67fcf94c78fd6006529887b43ca99e6ecbdbfb6df100cd4d85b4627402ac/wgpu-0.33.0-py3-none-manylinux_2_28_x86_64.whl")
set(_wgpu_hash_Linux_x64 "5e13ce9f94350f7c70de9edb0fd2843dd38f474fac5aaaca01611ef6dc011c96")
set(_wgpu_url_Linux_arm64 "https://files.pythonhosted.org/packages/a6/8a/d1d157f9d7a850c7490c70e7f750214f8725a171f766dc34470f7a616a22/wgpu-0.33.0-py3-none-manylinux_2_28_aarch64.whl")
set(_wgpu_hash_Linux_arm64 "2283de06150cb8a76d60e5dcbf4646fddc4d8b13dc38de3369fb04b8009ce787")

if (APPLE AND CMAKE_OSX_ARCHITECTURES)
    set(_wgpu_processor "${CMAKE_OSX_ARCHITECTURES}")
else ()
    set(_wgpu_processor "${CMAKE_SYSTEM_PROCESSOR}")
endif ()
if (_wgpu_processor MATCHES "^(x86_64|AMD64|amd64)$")
    set(_wgpu_platform "${CMAKE_SYSTEM_NAME}_x64")
elseif (_wgpu_processor MATCHES "^(aarch64|arm64|ARM64)$")
    set(_wgpu_platform "${CMAKE_SYSTEM_NAME}_arm64")
else ()
    set(_wgpu_platform "")
endif ()

set(WGPU_PKG "")
if (DEFINED _wgpu_url_${_wgpu_platform})
    if (WIN32)
        set(_wgpu_source "wgpu_native-release.dll")
        set(_wgpu_destination "${DESTDIR}/bin/wgpu_native.dll")
    else ()
        set(_wgpu_source "libwgpu_native-release${CMAKE_SHARED_LIBRARY_SUFFIX}")
        set(_wgpu_destination "${DESTDIR}/lib/libwgpu_native${CMAKE_SHARED_LIBRARY_SUFFIX}")
    endif ()
    # A wheel is a zip file, which CMake only unpacks by that name.
    ExternalProject_Add(dep_WGPU
        URL ${_wgpu_url_${_wgpu_platform}}
        URL_HASH SHA256=${_wgpu_hash_${_wgpu_platform}}
        DOWNLOAD_DIR ${DEP_DOWNLOAD_DIR}/WGPU
        DOWNLOAD_NAME wgpu-0.33.0-${_wgpu_platform}.zip
        CONFIGURE_COMMAND ""
        BUILD_COMMAND ""
        INSTALL_COMMAND ${CMAKE_COMMAND} -E copy "<SOURCE_DIR>/wgpu/resources/${_wgpu_source}" "${_wgpu_destination}"
    )
    set(WGPU_PKG dep_WGPU)
endif ()

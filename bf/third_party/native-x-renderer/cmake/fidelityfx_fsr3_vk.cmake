# AMD FSR 3.1's upscaler built from AMD's source for the Linux build (D809).
#
# AMD ships its FSR libraries for Windows only (the signed DLLs of src/fsr.cpp). On Linux FSR 3.1 is built here from
# the FidelityFX SDK 1.1.4 (thirdparty/fidelityfx-fsr3-vk: the upscaler, its Vulkan backend and GLSL shaders, MIT; the
# SDK's last release with a Vulkan backend in source), as a static library linked into the game.
#
# Its shaders are SPIR-V in C headers that the SDK makes with a Windows tool (FidelityFX_SC.exe). Here a
# glslangValidator is built from DiligentCore's glslang (a host tool, never shipped) and cmake/ffx_glsl_permutations.py
# does what that tool does.
#
# Sets NATIVE_X_RENDERER_FSR_SOURCE_TARGET (the library's target) when it is available.

set(_nxr_fsr3_dir "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/fidelityfx-fsr3-vk")
set(_nxr_glslang_src "${NATIVE_X_RENDERER_DILIGENT_DIR}/ThirdParty/glslang")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(NOT EXISTS "${_nxr_fsr3_dir}/sdk/src/backends/vk/ffx_vk.cpp" OR NOT EXISTS "${_nxr_glslang_src}/CMakeLists.txt" OR
   NOT Python3_Interpreter_FOUND)
  message(WARNING "NativeXRenderer: FSR 3 from source needs ${_nxr_fsr3_dir}, DiligentCore's glslang and Python 3: no FSR")
  return()
endif()

include(ExternalProject)
set(_nxr_glslang_bin "${CMAKE_BINARY_DIR}/_deps/nxr-glslang")
ExternalProject_Add(nxr_glslang_validator
    SOURCE_DIR "${_nxr_glslang_src}"
    BINARY_DIR "${_nxr_glslang_bin}/build"
    INSTALL_DIR "${_nxr_glslang_bin}/install"
    CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR> -DENABLE_OPT=OFF -DENABLE_HLSL=OFF
               -DENABLE_GLSLANG_BINARIES=ON -DGLSLANG_TESTS=OFF -DBUILD_TESTING=OFF -DENABLE_SPVREMAPPER=OFF
               -DBUILD_SHARED_LIBS=OFF -DCMAKE_POLICY_VERSION_MINIMUM=3.5
               "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target glslang-standalone --config Release
    INSTALL_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target install --config Release
    BUILD_BYPRODUCTS "${_nxr_glslang_bin}/install/bin/glslang${CMAKE_EXECUTABLE_SUFFIX}"
    EXCLUDE_FROM_ALL TRUE)
set(_nxr_glslang_exe "${_nxr_glslang_bin}/install/bin/glslang${CMAKE_EXECUTABLE_SUFFIX}")

# The permutation headers (made again when a shader, a GPU header or the generator changes).
set(_nxr_fsr3_headers "${CMAKE_BINARY_DIR}/_deps/nxr-fsr3-shaders")
file(GLOB_RECURSE _nxr_fsr3_shader_inputs CONFIGURE_DEPENDS
     "${_nxr_fsr3_dir}/sdk/src/backends/vk/shaders/fsr3upscaler/*.glsl" "${_nxr_fsr3_dir}/sdk/include/FidelityFX/gpu/*.h")
cmake_host_system_information(RESULT _nxr_cores QUERY NUMBER_OF_LOGICAL_CORES)
add_custom_command(
    OUTPUT "${_nxr_fsr3_headers}/ffx_fsr3upscaler_permutations.stamp"
    COMMAND ${Python3_EXECUTABLE} -I "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ffx_glsl_permutations.py" "${_nxr_glslang_exe}"
            "${_nxr_fsr3_dir}" "${_nxr_fsr3_headers}" ${_nxr_cores}
    DEPENDS nxr_glslang_validator "${CMAKE_CURRENT_SOURCE_DIR}/cmake/ffx_glsl_permutations.py" ${_nxr_fsr3_shader_inputs}
    COMMENT "FSR 3.1's Vulkan shaders (FidelityFX SDK 1.1.4, glslang)"
    VERBATIM)
add_custom_target(nxr_fsr3_shaders DEPENDS "${_nxr_fsr3_headers}/ffx_fsr3upscaler_permutations.stamp")

set(_s "${_nxr_fsr3_dir}/sdk/src")
add_library(nxr_ffx_fsr3_vk STATIC
    "${_s}/components/fsr3upscaler/ffx_fsr3upscaler.cpp"
    "${_s}/backends/vk/ffx_vk.cpp"
    "${_s}/backends/shared/ffx_shader_blobs.cpp"
    "${_s}/backends/shared/blob_accessors/ffx_fsr3upscaler_shaderblobs.cpp"
    "${_s}/shared/ffx_assert.cpp"
    "${_s}/shared/ffx_breadcrumbs_list.cpp"
    "${_s}/shared/ffx_message.cpp"
    "${_s}/shared/ffx_object_management.cpp"
    "${_nxr_fsr3_dir}/ffx_no_frame_generation.cpp")
add_dependencies(nxr_ffx_fsr3_vk nxr_fsr3_shaders)
target_include_directories(nxr_ffx_fsr3_vk SYSTEM PUBLIC "${_nxr_fsr3_dir}/sdk/include")
target_include_directories(nxr_ffx_fsr3_vk SYSTEM PRIVATE
    "${_nxr_fsr3_dir}/sdk/include/FidelityFX/host" "${_s}/shared" "${_s}/components" "${_s}/backends/shared"
    "${_s}/backends/shared/blob_accessors" "${_nxr_fsr3_headers}")
# Linux's wchar_t is 4 bytes (Windows' 2), so FSR 3.1's context, which holds names, needs twice AMD's default room
# (thirdparty/fidelityfx-fsr3-vk/README.md). FFX_GCC: the SDK's GCC and Clang path. The compatibility header gives
# the few Microsoft C library names the SDK uses. Vulkan through volk, as DiligentCore: the functions the backend calls
# by name are volk's pointers, loaded by DiligentCore.
target_compile_definitions(nxr_ffx_fsr3_vk PUBLIC FFX_GCC FFX_SDK_DEFAULT_CONTEXT_SIZE=262144 PRIVATE FFX_FSR3UPSCALER
                           VK_NO_PROTOTYPES)
target_compile_options(nxr_ffx_fsr3_vk PRIVATE -include "${_nxr_fsr3_dir}/ffx_linux_compat.h" -w)
target_link_libraries(nxr_ffx_fsr3_vk PRIVATE volk::volk)
set_target_properties(nxr_ffx_fsr3_vk PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17)
set(NATIVE_X_RENDERER_FSR_SOURCE_TARGET nxr_ffx_fsr3_vk)

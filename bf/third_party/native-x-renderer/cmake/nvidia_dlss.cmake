# NVIDIA's DLSS SDK from NVIDIA's own repository (github.com/NVIDIA/DLSS), pinned to a release tag and every file checked
# by its SHA-256 (17 Nov 2026, D805): the headers, the NGX loader library and the DLSS Super Resolution runtime.
# DiligentCore's SuperResolution module fetched an unpinned third-party copy (DiligentGraphics/DLSS-Headers, "master",
# DLSS 310.5.3); this folder takes its place (FETCHCONTENT_SOURCE_DIR_DLSS-HEADERS) with the same targets: DLSS-Headers
# (the include path), DLSS-NGX (the loader) and copy_dlss_dlls(target). Licence: LICENSE.txt, the NVIDIA RTX SDKs
# licence (the runtime may be shipped inside an application; the game credits DLSS).
set(NXR_DLSS_TAG "v310.9.16")
set(NXR_DLSS_VERSION "310.9.16")
set(_nxr_dlss_dir "${CMAKE_BINARY_DIR}/_deps/nvidia-dlss-${NXR_DLSS_VERSION}")
set(_nxr_dlss_files
    "include/nvsdk_ngx.h=DC38E7467CF415379C9D12AE1B6E4A494C453ED92720FB53E92AECB523E7B848"
    "include/nvsdk_ngx_defs.h=EA23F33497CD274860D1C25A97644FCE807DCB0037C594547203343103FAD03E"
    "include/nvsdk_ngx_defs_dlssd.h=2E97FE1595B1334F71B51724F2CB67496E8C296A7A2EEC5606DA53055882E716"
    "include/nvsdk_ngx_defs_dlssg.h=C29765AB9E0125F9D724AE9811CC2ABE03738D17486EC8EEE80D78A1504549E1"
    "include/nvsdk_ngx_defs_vk.h=0A24D0861ACE7D6B9362A67B7F08BEA1B33EA123C5CE730B19133DE8A891D031"
    "include/nvsdk_ngx_helpers.h=5BCBADFE7478B802CF6D3ACA4DC5DDD7D0889B99726E69C63F9E9BD555F44471"
    "include/nvsdk_ngx_helpers_cuda.h=F2851A76107BDF4FBCB7B261F3C35573C312D8ECB4BC18FB02D9E2CEC7705042"
    "include/nvsdk_ngx_helpers_d3d.h=EC75224F36ED6580BAAF250FA83620405AD81A1D98C2C436654A0C9CF6A6B8BA"
    "include/nvsdk_ngx_helpers_dlssd.h=A25FDDA925B479DFE869593AEBA311EF08793DA54E0391F2FE2FE756CBEF5532"
    "include/nvsdk_ngx_helpers_dlssd_cuda.h=7E35CDE214D905346A487B9A28C05D35E1C55B480E237FE3DE69580A7E332730"
    "include/nvsdk_ngx_helpers_dlssd_d3d.h=6DF9D02C6F47FEEE3AFC8D12340A9F554A7DDCE4DDACB1B6A13A42B26C2C6293"
    "include/nvsdk_ngx_helpers_dlssd_vk.h=11DF8FBDA532A97FE867C8EF2B40058B49B7898183710F3468E55B1EEDB8F40B"
    "include/nvsdk_ngx_helpers_dlssg.h=6881D21419C40C78EC948B326902ECE09FC112B0223144D51C4905F3FCED7A1F"
    "include/nvsdk_ngx_helpers_dlssg_d3d.h=6335EBCB95DE39A361E87FE0257D6CE0723E5D8DEAA15DB3B35AFACF2B3F4220"
    "include/nvsdk_ngx_helpers_dlssg_vk.h=B371D90B9F4372B9A415E68A0AFBDC2F31B7B552E219A9637D848749BC965316"
    "include/nvsdk_ngx_helpers_vk.h=C192BFF72138F12F770DB48E12C1D8F712DFC81EA0E8E055EBB27D8DD1B31623"
    "include/nvsdk_ngx_loader.h=ABDF5F66A692620538357D29FDF78E3E2A677EE8140B7A638962ECB766585E75"
    "include/nvsdk_ngx_params.h=943BC8CC5CDAE03B6303016FBAD3183636F2335AE27A2D18776798C3B4EFABBC"
    "include/nvsdk_ngx_params_dlssd.h=D41E3BA8F1D72583B55273092C99BF426DC4A0D46DE827229E25D5B1325A370E"
    "include/nvsdk_ngx_params_dlssg.h=C24FA5AA68FFA2808C828B75CFA32843F1606F80A145F84055AC450D7E6C74AD"
    "include/nvsdk_ngx_standalone_common.h=38413C3338B0AEA0202C07DA95D426BFEE7080A42913823FA2D9DD585B087B53"
    "include/nvsdk_ngx_standalone_cuda.h=B23436ED5040051AC8E81554C9AF080F2463C941435BBC3B82222E5431A09499"
    "include/nvsdk_ngx_vk.h=2D364CE7132881EB669E9498FD570D74CBA563B1FBEBC82C235F8E1AD2DD8B6D"
    "LICENSE.txt=D4216E39EBEF5F9B50A6712EBB37BEEB5379862A67733A9999C651F21592AAF0"
    "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib=BC43DF9EC032004FDE681D3E3AFD01CDE239E03A0125B822E88674C84287F99C"
    "lib/Windows_x86_64/rel/nvngx_dlss.dll=D00B5B0AB29C3CA101B70C3A5ECB3A01B7EF33766A3383A28A18623083E6123E"
    "lib/Linux_x86_64/libnvsdk_ngx.a=D3C50BB0D9624FC35E502A8E929B8FC1E2B505017EBDB84C0D5B627E11A235DF"
    "lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.310.9.16=30982C937AFED85C96B8D313323DE9A650A2EEC6DE1BB0F714B21750F4CE98F6"
)
set(NXR_DLSS_OK TRUE)
foreach(_entry ${_nxr_dlss_files})
  string(REPLACE "=" ";" _pair "${_entry}")
  list(GET _pair 0 _file)
  list(GET _pair 1 _hash)
  # Only this platform's binaries.
  if(_file MATCHES "^lib/Windows" AND NOT WIN32)
    continue()
  endif()
  if(_file MATCHES "^lib/Linux" AND WIN32)
    continue()
  endif()
  set(_dest "${_nxr_dlss_dir}/${_file}")
  if(EXISTS "${_dest}")
    file(SHA256 "${_dest}" _have)
    string(TOUPPER "${_have}" _have)
    if(NOT _have STREQUAL _hash)
      file(REMOVE "${_dest}")
    endif()
  endif()
  if(NOT EXISTS "${_dest}")
    file(DOWNLOAD "https://github.com/NVIDIA/DLSS/raw/${NXR_DLSS_TAG}/${_file}" "${_dest}.part" STATUS _status
         EXPECTED_HASH SHA256=${_hash})
    list(GET _status 0 _code)
    if(_code EQUAL 0)
      file(RENAME "${_dest}.part" "${_dest}")
    else()
      file(REMOVE "${_dest}.part")
      message(WARNING "NativeXRenderer: NVIDIA's ${_file} (DLSS ${NXR_DLSS_VERSION}) could not be downloaded (${_status})")
      set(NXR_DLSS_OK FALSE)
    endif()
  endif()
endforeach()
if(NXR_DLSS_OK)
  file(WRITE "${_nxr_dlss_dir}/CMakeLists.txt" [=[
# Written by native_x_renderer/cmake/nvidia_dlss.cmake: NVIDIA's DLSS SDK files as DiligentCore's DLSS-Headers targets.
cmake_minimum_required(VERSION 3.10)
add_library(DLSS-Headers INTERFACE)
target_include_directories(DLSS-Headers INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
add_library(DLSS-NGX STATIC IMPORTED GLOBAL)
if(WIN32)
  set_target_properties(DLSS-NGX PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
  set(DLSS_RUNTIME "${CMAKE_CURRENT_SOURCE_DIR}/lib/Windows_x86_64/rel/nvngx_dlss.dll" CACHE INTERNAL "DLSS runtime")
else()
  set_target_properties(DLSS-NGX PROPERTIES IMPORTED_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/lib/Linux_x86_64/libnvsdk_ngx.a")
  file(GLOB _so "${CMAKE_CURRENT_SOURCE_DIR}/lib/Linux_x86_64/rel/libnvidia-ngx-dlss.so.*")
  set(DLSS_RUNTIME "${_so}" CACHE INTERNAL "DLSS runtime")
endif()
function(copy_dlss_dlls TARGET_NAME)
  add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${DLSS_RUNTIME}" "$<TARGET_FILE_DIR:${TARGET_NAME}>"
    COMMENT "Copying NVIDIA's DLSS runtime for ${TARGET_NAME}")
endfunction()
]=])
  set(FETCHCONTENT_SOURCE_DIR_DLSS-HEADERS "${_nxr_dlss_dir}" CACHE PATH "NVIDIA's DLSS SDK (nvidia_dlss.cmake)" FORCE)
  set(NATIVE_X_RENDERER_DLSS_LICENSE "${_nxr_dlss_dir}/LICENSE.txt" CACHE INTERNAL "NVIDIA's DLSS SDK licence")
  message(STATUS "NativeXRenderer: NVIDIA DLSS ${NXR_DLSS_VERSION} from NVIDIA's repository (${_nxr_dlss_dir})")
endif()

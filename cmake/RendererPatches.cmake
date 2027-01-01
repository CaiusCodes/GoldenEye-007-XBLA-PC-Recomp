# The native renderer's libraries, as submodules pinned to upstream commits
# plus this project's small changes in patches/ (applied at configure time the
# same way as patches/rexglue.patch, see RexgluePatch.cmake):
#   thirdparty/plume        Plume (MIT), the D3D12/Vulkan rendering layer;
#                           patches/plume.patch
#   thirdparty/XenosRecomp  XenosRecomp (MIT), the Xenos shader recompiler, and
#                           its bundled DirectX Shader Compiler binaries;
#                           patches/xenosrecomp.patch
#
# To return a submodule to pristine upstream:
#   git -C thirdparty/<name> checkout -- .  &&  git -C thirdparty/<name> clean -fd

include("${CMAKE_CURRENT_LIST_DIR}/SubmodulePatch.cmake")

set(GE_PLUME_DIR "${CMAKE_CURRENT_LIST_DIR}/../thirdparty/plume")
set(GE_XENOSRECOMP_DIR "${CMAKE_CURRENT_LIST_DIR}/../thirdparty/XenosRecomp")
cmake_path(NORMAL_PATH GE_PLUME_DIR)
cmake_path(NORMAL_PATH GE_XENOSRECOMP_DIR)
ge_apply_submodule_patch(Plume "${GE_PLUME_DIR}"
    e0c8871b930dc1a6544bf457f2348c456b9d7e13
    "${CMAKE_CURRENT_LIST_DIR}/../patches/plume.patch"
    contrib/D3D12MemoryAllocator/include/D3D12MemAlloc.h)
ge_apply_submodule_patch(XenosRecomp "${GE_XENOSRECOMP_DIR}"
    990d03b28a27b50277ee5d8d942e1c5f873869d1
    "${CMAKE_CURRENT_LIST_DIR}/../patches/xenosrecomp.patch"
    thirdparty/dxc-bin/bin/x64/dxcompiler.dll)

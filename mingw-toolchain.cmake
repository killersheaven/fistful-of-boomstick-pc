# Cross-compile the Windows exes with llvm-mingw
# (https://github.com/mstorsjo/llvm-mingw, UCRT build).
#
# Point LLVM_MINGW at the unpacked toolchain, either as
#   -DLLVM_MINGW=/path/to/llvm-mingw   or the LLVM_MINGW environment variable.
# With neither, the x86_64-w64-mingw32-* tools are taken from PATH.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT LLVM_MINGW AND DEFINED ENV{LLVM_MINGW})
    set(LLVM_MINGW "$ENV{LLVM_MINGW}")
endif()
# Toolchain files are re-read by try_compile; pass the setting through.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES LLVM_MINGW)

if(LLVM_MINGW)
    set(_tc_bin "${LLVM_MINGW}/bin/")
    set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW}/x86_64-w64-mingw32")
else()
    set(_tc_bin "")
endif()

# On a Windows host (build.ps1) the tools carry .exe.
if(CMAKE_HOST_WIN32 AND LLVM_MINGW)
    set(_tc_exe ".exe")
else()
    set(_tc_exe "")
endif()
set(CMAKE_C_COMPILER   ${_tc_bin}x86_64-w64-mingw32-clang${_tc_exe})
set(CMAKE_CXX_COMPILER ${_tc_bin}x86_64-w64-mingw32-clang++${_tc_exe})
set(CMAKE_RC_COMPILER  ${_tc_bin}x86_64-w64-mingw32-windres${_tc_exe})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

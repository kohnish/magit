# Cross-compile for Windows (MinGW-w64 GNU target).
#
#   cmake -B build-windows \
#       -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/windows.cmake
#
# Prefers a real MinGW-w64 toolchain (x86_64-w64-mingw32-gcc) when one is
# installed.  Otherwise falls back to `zig cc`, which is a drop-in C
# cross-compiler: wrapper scripts named like a MinGW toolchain are
# generated into the build tree, so configure scripts that look for
# x86_64-w64-mingw32-* tools keep working unchanged.
#
# Note: magit-server performs no network operations, so libgit2 is built
# with USE_HTTPS=OFF on Windows (see ext/libgit2/CMakeLists.txt) and the
# OpenSSL ExternalProject is skipped entirely.

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

# ExternalProject sub-builds reuse this toolchain file via COMPILE_OPT;
# keep the path absolute so it resolves from their binary dirs.
if(CMAKE_TOOLCHAIN_FILE AND NOT CMAKE_TOOLCHAIN_FILE MATCHES "^/")
    get_filename_component(CMAKE_TOOLCHAIN_FILE "${CMAKE_TOOLCHAIN_FILE}"
                            ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
endif()

# Re-running this toolchain file is how ExternalProject sub-builds pick
# up the same compiler; COMPILE_OPT carries that along.  When zig
# wrappers were generated, also expose that bin dir so sub-builds can
# find helper tools (windres) via find_program.
set(COMPILE_OPT "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")

find_program(MINGW_CC NAMES x86_64-w64-mingw32-gcc x86_64-w64-mingw32-clang
             NO_CMAKE_FIND_ROOT_PATH)
find_program(MINGW_CXX NAMES x86_64-w64-mingw32-g++ x86_64-w64-mingw32-clang++
             NO_CMAKE_FIND_ROOT_PATH)
find_program(MINGW_AR NAMES x86_64-w64-mingw32-ar NO_CMAKE_FIND_ROOT_PATH)
find_program(MINGW_RANLIB NAMES x86_64-w64-mingw32-ranlib
             NO_CMAKE_FIND_ROOT_PATH)
find_program(ZIG_EXE NAMES zig NO_CMAKE_FIND_ROOT_PATH)
find_program(LLVM_WINDRES NAMES llvm-windres windres
             NO_CMAKE_FIND_ROOT_PATH)

if(MINGW_CC)
    set(CMAKE_C_COMPILER "${MINGW_CC}")
    if(MINGW_CXX)
        set(CMAKE_CXX_COMPILER "${MINGW_CXX}")
    endif()
    if(MINGW_AR)
        set(CMAKE_AR "${MINGW_AR}")
    endif()
    if(MINGW_RANLIB)
        set(CMAKE_RANLIB "${MINGW_RANLIB}")
    endif()
elseif(ZIG_EXE)
    message(STATUS "No MinGW toolchain found; using zig cc as "
                   "x86_64-w64-mingw32-* (${ZIG_EXE})")

    set(MINGW_BINDIR "${CMAKE_BINARY_DIR}/mingw-tools")
    file(MAKE_DIRECTORY "${MINGW_BINDIR}")

    # Binutils front-ends pass args through to zig's llvm-* equivalents;
    # gcc/g++ are zig cc/c++ with the explicit Windows target.
    foreach(tool IN ITEMS gcc g++ ar ranlib nm dlltool strip objcopy rc)
        if(tool STREQUAL "gcc")
            set(zigargs "cc -target x86_64-windows-gnu")
        elseif(tool STREQUAL "g++")
            set(zigargs "c++ -target x86_64-windows-gnu")
        else()
            set(zigargs "${tool}")
        endif()
        set(wrapper "${MINGW_BINDIR}/x86_64-w64-mingw32-${tool}")
        file(WRITE "${wrapper}"
             "#!/bin/sh\nexec \"${ZIG_EXE}\" ${zigargs} \"\$@\"\n")
        file(CHMOD "${wrapper}"
             PERMISSIONS
             OWNER_READ OWNER_WRITE OWNER_EXECUTE
             GROUP_READ GROUP_EXECUTE
             WORLD_READ WORLD_EXECUTE)
    endforeach()

    # libgit2 embeds a version resource (git2.rc) and CMake's MinGW RC
    # support shells out to `windres`.  zig has no windres; use the LLVM
    # one when available.  The unprefixed name is what CMake searches
    # for; CMAKE_PROGRAM_PATH (added to COMPILE_OPT below) puts this
    # directory on the sub-builds' program search path.
    if(LLVM_WINDRES)
        # llvm-windres runs its own clang preprocessor, which knows
        # nothing about zig's bundled mingw headers; point it at them.
        execute_process(COMMAND "${ZIG_EXE}" env
                        OUTPUT_VARIABLE zig_env
                        OUTPUT_STRIP_TRAILING_WHITESPACE
                        ERROR_QUIET)
        string(REGEX MATCH "lib_dir = \"([^\"]+)\"" _ "${zig_env}")
        set(ZIG_LIB_DIR "${CMAKE_MATCH_1}")
        set(ZIG_MINGW_INCLUDE "${ZIG_LIB_DIR}/libc/include/any-windows-any")
        if(NOT IS_DIRECTORY "${ZIG_MINGW_INCLUDE}")
            set(ZIG_MINGW_INCLUDE "")
            message(WARNING "Could not locate zig's mingw headers; "
                            ".rc preprocessing may fail")
        endif()
        foreach(wname IN ITEMS windres x86_64-w64-mingw32-windres)
            set(wrapper "${MINGW_BINDIR}/${wname}")
            if(ZIG_MINGW_INCLUDE)
                file(WRITE "${wrapper}"
                     "#!/bin/sh\nexec \"${LLVM_WINDRES}\" "
                     "--include-dir=\"${ZIG_MINGW_INCLUDE}\" \"\$@\"\n")
            else()
                file(WRITE "${wrapper}"
                     "#!/bin/sh\nexec \"${LLVM_WINDRES}\" \"\$@\"\n")
            endif()
            file(CHMOD "${wrapper}"
                 PERMISSIONS
                 OWNER_READ OWNER_WRITE OWNER_EXECUTE
                 GROUP_READ GROUP_EXECUTE
                 WORLD_READ WORLD_EXECUTE)
        endforeach()
        set(MINGW_WINDRES "${MINGW_BINDIR}/windres")
    else()
        message(WARNING "Neither llvm-windres nor windres found; "
                        "building targets with .rc resources will fail")
    endif()

    set(T x86_64-w64-mingw32-)
    set(CMAKE_C_COMPILER   "${MINGW_BINDIR}/${T}gcc")
    set(CMAKE_CXX_COMPILER "${MINGW_BINDIR}/${T}g++")
    set(CMAKE_AR           "${MINGW_BINDIR}/${T}ar")
    set(CMAKE_RANLIB       "${MINGW_BINDIR}/${T}ranlib")
    set(CMAKE_NM           "${MINGW_BINDIR}/${T}nm")
    set(CMAKE_STRIP        "${MINGW_BINDIR}/${T}strip")
    set(CMAKE_DLLTOOL      "${MINGW_BINDIR}/${T}dlltool")
else()
    message(FATAL_ERROR
        "windows.cmake: neither a MinGW-w64 toolchain "
        "(x86_64-w64-mingw32-gcc) nor zig was found on PATH")
endif()

if(MINGW_BINDIR)
    list(APPEND COMPILE_OPT "-DCMAKE_PROGRAM_PATH=${MINGW_BINDIR}")
endif()
if(MINGW_WINDRES)
    # -D rather than set(): sub-builds may already have cached the
    # default `windres` from a previous configure.
    list(APPEND COMPILE_OPT "-DCMAKE_RC_COMPILER=${MINGW_WINDRES}")
endif()

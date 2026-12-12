# Explicit GCC toolchain (native build).
#
#   cmake -B build-gcc \
#       -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/gcc.cmake

set(CMAKE_C_COMPILER gcc)
set(CMAKE_CXX_COMPILER g++)
set(COMPILE_OPT "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
                 "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")

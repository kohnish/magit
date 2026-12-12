set(lib_name "libgit2")
if(BUILD_SHARED_LIBS)
    pkg_check_modules(LIBGIT2 ${lib_name} REQUIRED)
    if("${CMAKE_HOST_SYSTEM_NAME}" STREQUAL "MSYS")
        message("Msys has no proper pkgconfig for ${lib_name}")
    else()
        add_library(${lib_name} SHARED IMPORTED GLOBAL)
        set_target_properties(${lib_name} PROPERTIES IMPORTED_LOCATION ${pkgcfg_lib_LIBGIT2_git2})
        if("${LIBGIT2_INCLUDE_DIRS}" STREQUAL "")
            message("No include dir for ${lib_name}")
        else()
            set_target_properties(${lib_name} PROPERTIES INTERFACE_INCLUDE_DIRECTORIES ${LIBGIT2_INCLUDE_DIRS})
        endif()
    endif()
else()
    set(inst_prefix "${PROJECT_BINARY_DIR}/ext/${lib_name}")
    # magit-server performs no network operations; on Windows skip TLS
    # backends entirely so no OpenSSL/WinHTTP/Schannel is required.
    set(libgit2_https_arg "")
    if(WIN32)
        set(libgit2_https_arg "-DUSE_HTTPS=OFF")
    endif()
    ExternalProject_Add(${lib_name}_build
        URL https://github.com/libgit2/libgit2/archive/refs/tags/v1.9.6.tar.gz
        CMAKE_ARGS ${COMPILE_OPT} ${libgit2_https_arg} -DCMAKE_INSTALL_PREFIX=${inst_prefix} -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_LIBDIR=${inst_prefix}/lib -DBUILD_TESTS=OFF -DBUILD_CLI=OFF
        URL_HASH SHA256=a88a42a4ea9bdab7aa8686eead3bf7d9c6dd74529caca16ab22eaa92433d31d9
        BUILD_BYPRODUCTS ${inst_prefix}/lib/${lib_name}.a
        DOWNLOAD_EXTRACT_TIMESTAMP ON
    )
    add_library(${lib_name} STATIC IMPORTED GLOBAL)
    if(NOT WIN32)
        add_dependencies(${lib_name} ${lib_name}_build openssl_build)
    else()
        add_dependencies(${lib_name} ${lib_name}_build)
    endif()
    file(MAKE_DIRECTORY ${inst_prefix}/include)
    set_target_properties(${lib_name} PROPERTIES
        IMPORTED_LOCATION ${inst_prefix}/lib/${lib_name}.a
        INTERFACE_INCLUDE_DIRECTORIES ${inst_prefix}/include
    )
endif()

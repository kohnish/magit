set(src
    magit_server.c
    msgpack_handler.c
    util.c
    dispatch.c
    repo.c
    common.c
    log.c
    ops/log.c
    ops/refs.c
    ops/status.c
    ops/diff.c
    ops/stash.c
    ops/config.c
)

set(lib
    klib
    libutf8proc
    libuv
    libgit2
    libmsgpack-c
)

if(WIN32)
    # ssl/crypto are not built on Windows (libgit2 uses USE_HTTPS=OFF)
    # and z/pcre are only needed by libgit2's system-backend deps,
    # which are bundled into libgit2.a on Windows.
    list(APPEND lib
                advapi32
                bcrypt
                dbghelp
                gdi32
                iphlpapi
                ntdll
                psapi
                rpcrt4
                secur32
                sspicli
                userenv
                ws2_32
                wsock32
    )
else()
    list(APPEND lib ssl crypto z pcre)
    if(UNIX AND NOT APPLE)
        list(APPEND lib
            dl
            pthread
            )
    endif()
endif()

set(inc
    ${PROJECT_BINARY_DIR}/include
    )

add_executable(${proj_name}
    ${src}
)

set(compile_opt
    # -Wall
    # -Wextra
    # -Werror
    -Wcast-align
    -Werror=vla
)

target_compile_options(${proj_name} PRIVATE
    ${compile_opt}
)

target_include_directories(${proj_name} SYSTEM PRIVATE
    ${inc}
)

target_include_directories(${proj_name} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(${proj_name}
    ${lib}
)

install(TARGETS ${proj_name} RUNTIME DESTINATION ${PROJECT_SOURCE_DIR}/bin/)

if(ENABLE_TESTS)
    set(test_executable_name test-${proj_name})
    list(APPEND src
        test_magit_server.c
    )
    list(REMOVE_ITEM src
        magit_server.c
    )
    list(APPEND lib
        libunity
    )
    add_executable(${test_executable_name}
        ${src}
    )
    target_compile_options(${test_executable_name} PRIVATE
        ${compile_opt}
    )
    target_include_directories(${test_executable_name} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
    )
    target_link_libraries(${test_executable_name}
        ${lib}
    )
endif()

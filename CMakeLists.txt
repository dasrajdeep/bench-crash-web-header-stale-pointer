cmake_minimum_required(VERSION 3.16)

project(webscanrepro LANGUAGES C)

include(CTest)

option(WEBSCANREPRO_ENABLE_ASAN "Enable AddressSanitizer" ON)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

function(webscanrepro_configure_target target sanitize)
    target_include_directories(${target} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    if(WIN32)
        target_link_libraries(${target} PRIVATE ws2_32)
    endif()
    target_compile_definitions(${target} PRIVATE
        $<$<AND:$<BOOL:${sanitize}>,$<BOOL:${WEBSCANREPRO_ENABLE_ASAN}>>:WEBSCANREPRO_ASAN_ENABLED=1>
    )
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
        if(sanitize AND WEBSCANREPRO_ENABLE_ASAN)
            target_compile_options(${target} PRIVATE /fsanitize=address)
            target_link_options(${target} PRIVATE /INCREMENTAL:NO)
        endif()
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
        if(sanitize AND WEBSCANREPRO_ENABLE_ASAN)
            target_compile_options(${target} PRIVATE
                -g -fsanitize=address -fno-omit-frame-pointer
            )
            target_link_options(${target} PRIVATE
                -fsanitize=address
            )
        endif()
    endif()
endfunction()

add_executable(webscanrepro_fixed
    src/header_buffer.c
    src/http_server.c
    src/platform.c
    src/server_main.c
)
webscanrepro_configure_target(webscanrepro_fixed ON)

add_executable(webscanrepro_vulnerable
    src/header_buffer.c
    src/http_server.c
    src/platform.c
    src/server_main.c
)
target_compile_definitions(webscanrepro_vulnerable PRIVATE
    WEBSCANREPRO_VULNERABLE=1
)
webscanrepro_configure_target(webscanrepro_vulnerable ON)

add_executable(webscanrepro_core
    src/header_buffer.c
    src/http_server.c
    src/platform.c
    src/server_main.c
)
target_compile_definitions(webscanrepro_core PRIVATE
    WEBSCANREPRO_VULNERABLE=1
    WEBSCANREPRO_CORE_TRIGGER=1
)
webscanrepro_configure_target(webscanrepro_core OFF)
if(MSVC)
    target_compile_options(webscanrepro_core PRIVATE /Zi)
else()
    target_compile_options(webscanrepro_core PRIVATE -g)
endif()

add_executable(webscanrepro_driver src/repro_driver.c src/platform.c)
target_include_directories(webscanrepro_driver PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
if(WIN32)
    target_link_libraries(webscanrepro_driver PRIVATE ws2_32)
endif()
webscanrepro_configure_target(webscanrepro_driver OFF)

if(MSVC AND WEBSCANREPRO_ENABLE_ASAN)
    get_filename_component(_compiler_dir "${CMAKE_C_COMPILER}" DIRECTORY)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_asan_runtime_name "clang_rt.asan_dynamic-x86_64.dll")
    else()
        set(_asan_runtime_name "clang_rt.asan_dynamic-i386.dll")
    endif()
    set(_asan_runtime "${_compiler_dir}/${_asan_runtime_name}")
    if(EXISTS "${_asan_runtime}")
        foreach(_server_target webscanrepro_fixed webscanrepro_vulnerable)
            add_custom_command(TARGET ${_server_target} POST_BUILD
                COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_asan_runtime}" "$<TARGET_FILE_DIR:${_server_target}>"
            )
        endforeach()
    endif()
endif()

if(BUILD_TESTING)
    set(_driver_args
        $<$<BOOL:${WEBSCANREPRO_ENABLE_ASAN}>:--require-asan>
    )

    add_test(NAME fixed_small_header
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_fixed>
            fixed GET 31000 255 ${_driver_args}
    )
    add_test(NAME fixed_get
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_fixed>
            fixed GET 31001 2048 ${_driver_args}
    )
    add_test(NAME fixed_post
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_fixed>
            fixed POST 31002 3072 ${_driver_args}
    )
    add_test(NAME vulnerable_get
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_vulnerable>
            vulnerable GET 31003 2048 ${_driver_args}
    )
    add_test(NAME vulnerable_post
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_vulnerable>
            vulnerable POST 31004 3072 ${_driver_args}
    )
    add_test(NAME over_limit_header
        COMMAND webscanrepro_driver
            $<TARGET_FILE:webscanrepro_vulnerable>
            reject GET 31005 17000 ${_driver_args}
    )
    set_tests_properties(
        fixed_small_header fixed_get fixed_post
        vulnerable_get vulnerable_post over_limit_header
        PROPERTIES RUN_SERIAL TRUE
    )
endif()

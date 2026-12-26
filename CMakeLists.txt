cmake_minimum_required(VERSION 3.16)
project(vcol VERSION 0.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(VCOL_BUILD_SHARED "Build shared libvcol library" ON)
option(VCOL_BUILD_STATIC "Build static libvcol library" ON)
option(VCOL_BUILD_CLI "Build the program vcol for the terminal" ON)
set(VCOL_ZSTD_PREFIX "" CACHE PATH "Optional prefix containing include/zstd.h and lib/libzstd.*")

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(OpenSSL REQUIRED)

if(VCOL_ZSTD_PREFIX)
    find_path(ZSTD_INCLUDE_DIR zstd.h PATHS "${VCOL_ZSTD_PREFIX}/include" NO_DEFAULT_PATH REQUIRED)
    find_library(ZSTD_LIBRARY NAMES zstd libzstd zstd_static PATHS "${VCOL_ZSTD_PREFIX}/lib" NO_DEFAULT_PATH REQUIRED)
else()
    find_package(PkgConfig QUIET)
    if(PKG_CONFIG_FOUND)
        pkg_check_modules(PC_ZSTD QUIET libzstd)
    endif()
    find_path(ZSTD_INCLUDE_DIR zstd.h HINTS ${PC_ZSTD_INCLUDE_DIRS} /opt/homebrew/include /usr/local/include REQUIRED)
    find_library(ZSTD_LIBRARY NAMES zstd libzstd zstd_static HINTS ${PC_ZSTD_LIBRARY_DIRS} /opt/homebrew/lib /usr/local/lib REQUIRED)
endif()

set(VCOL_SOURCES vcol/src/vcol/vcol.c)
set(VCOL_PUBLIC_HEADER vcol/src/vcol/vcol.h)

# the reader in Rust that every file from others goes through first (w5set_open_safe)
find_program(CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
set(VCOL_RUST_TARGET "" CACHE STRING "Rust target, when it is not that of cargo")
if(MINGW AND NOT VCOL_RUST_TARGET)
    set(VCOL_RUST_TARGET x86_64-pc-windows-gnu)
endif()
set(VCOL_SAFE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vcol/src/vcol/_safe")
set(VCOL_SAFE_OUT "${CMAKE_CURRENT_BINARY_DIR}/rust")
set(VCOL_SAFE_ARGS build --release --locked -p vcol-safe-ffi --manifest-path "${VCOL_SAFE_DIR}/Cargo.toml" --target-dir "${VCOL_SAFE_OUT}")
if(VCOL_RUST_TARGET)
    list(APPEND VCOL_SAFE_ARGS --target ${VCOL_RUST_TARGET})
    set(VCOL_SAFE_LIB "${VCOL_SAFE_OUT}/${VCOL_RUST_TARGET}/release")
else()
    set(VCOL_SAFE_LIB "${VCOL_SAFE_OUT}/release")
endif()
if(MSVC)
    set(VCOL_SAFE_LIB "${VCOL_SAFE_LIB}/vcol_safe_ffi.lib")
else()
    set(VCOL_SAFE_LIB "${VCOL_SAFE_LIB}/libvcol_safe_ffi.a")
endif()
file(GLOB VCOL_SAFE_SOURCES CONFIGURE_DEPENDS "${VCOL_SAFE_DIR}/src/*.rs" "${VCOL_SAFE_DIR}/ffi/src/*.rs" "${VCOL_SAFE_DIR}/Cargo.*" "${VCOL_SAFE_DIR}/ffi/Cargo.toml")
add_custom_command(OUTPUT "${VCOL_SAFE_LIB}" COMMAND ${CARGO} ${VCOL_SAFE_ARGS} DEPENDS ${VCOL_SAFE_SOURCES} VERBATIM)
add_custom_target(vcol_safe_ffi DEPENDS "${VCOL_SAFE_LIB}")

set(VCOL_LINK_LIBS
    $<BUILD_INTERFACE:${VCOL_SAFE_LIB}>
    $<INSTALL_INTERFACE:vcol_safe_ffi>
    ${ZSTD_LIBRARY}
    OpenSSL::Crypto
    ZLIB::ZLIB
    Threads::Threads
)
if(UNIX)
    list(APPEND VCOL_LINK_LIBS m)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND VCOL_LINK_LIBS ${CMAKE_DL_LIBS})
endif()
if(WIN32)
    list(APPEND VCOL_LINK_LIBS advapi32 ws2_32 userenv ntdll dbghelp synchronization bcrypt)
endif()

# against overwritten stacks and changed return addresses, where the compiler has it; _FORTIFY_SOURCE is set in vcol.c
option(VCOL_HARDENING "Hardening flags of the compiler and the linker" ON)
set(VCOL_HARD "")
if(VCOL_HARDENING AND NOT MSVC AND NOT WIN32)
    include(CheckCCompilerFlag)
    foreach(flag -fstack-protector-strong -fstack-clash-protection -fcf-protection=full -mbranch-protection=standard)
        string(MAKE_C_IDENTIFIER "VCOL_HAS${flag}" var)
        check_c_compiler_flag("-Werror ${flag}" ${var})
        if(${var})
            list(APPEND VCOL_HARD ${flag})
        endif()
    endforeach()
endif()

function(vcol_configure_target tgt)
    target_include_directories(${tgt}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/vcol/src/vcol>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${ZSTD_INCLUDE_DIR}
    )
    target_link_libraries(${tgt} PRIVATE ${VCOL_LINK_LIBS})
    target_compile_definitions(${tgt} PRIVATE VCOL_SAFE_RUST)
    add_dependencies(${tgt} vcol_safe_ffi)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W3 /fp:precise)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off ${VCOL_HARD})
    endif()
    if(VCOL_HARDENING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(${tgt} PRIVATE -Wl,-z,relro,-z,now,-z,noexecstack)
    endif()
    set_target_properties(${tgt} PROPERTIES
        OUTPUT_NAME vcol
        VERSION ${PROJECT_VERSION}
        SOVERSION 0
        PUBLIC_HEADER "${VCOL_PUBLIC_HEADER}"
    )
endfunction()

set(VCOL_EXPORT_TARGETS "")

if(VCOL_BUILD_STATIC)
    add_library(vcol_static STATIC ${VCOL_SOURCES})
    vcol_configure_target(vcol_static)
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows" AND MSVC)
        set_target_properties(vcol_static PROPERTIES OUTPUT_NAME vcol_static)
    endif()
    list(APPEND VCOL_EXPORT_TARGETS vcol_static)
endif()

if(VCOL_BUILD_SHARED)
    add_library(vcol_shared SHARED ${VCOL_SOURCES})
    vcol_configure_target(vcol_shared)
    set_target_properties(vcol_shared PROPERTIES POSITION_INDEPENDENT_CODE ON)
    list(APPEND VCOL_EXPORT_TARGETS vcol_shared)
    add_library(vcol::vcol ALIAS vcol_shared)
elseif(VCOL_BUILD_STATIC)
    add_library(vcol::vcol ALIAS vcol_static)
endif()

# the program for a terminal, with the library inside
if(VCOL_BUILD_CLI)
    add_executable(vcol_cli vcol/src/vcol/cmd/cmd.c ${VCOL_SOURCES})
    target_include_directories(vcol_cli PRIVATE vcol/src/vcol ${ZSTD_INCLUDE_DIR})
    target_compile_definitions(vcol_cli PRIVATE VCOL_SAFE_RUST)
    target_link_libraries(vcol_cli PRIVATE ${VCOL_LINK_LIBS})
    add_dependencies(vcol_cli vcol_safe_ffi)
    if(WIN32)
        target_link_libraries(vcol_cli PRIVATE shell32)
        if(NOT MSVC)
            enable_language(RC)
            target_sources(vcol_cli PRIVATE vcol/src/vcol/cmd.rc)
        endif()
    endif()
    if(MSVC)
        target_compile_options(vcol_cli PRIVATE /W3 /fp:precise)
    else()
        target_compile_options(vcol_cli PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off ${VCOL_HARD})
    endif()
    set_target_properties(vcol_cli PROPERTIES OUTPUT_NAME vcol RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
    install(TARGETS vcol_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -lm -ldl -lpthread")
elseif(WIN32)
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -ladvapi32 -lws2_32 -luserenv -lntdll -ldbghelp -lsynchronization -lbcrypt")
else()
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -lm -lpthread")
endif()

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/vcol.pc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/vcol.pc"
    @ONLY
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/vcolConfig.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/vcolConfig.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/vcol"
)

write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/vcolConfigVersion.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

install(TARGETS ${VCOL_EXPORT_TARGETS}
    EXPORT vcolTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    PUBLIC_HEADER DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(FILES "${VCOL_SAFE_LIB}" DESTINATION ${CMAKE_INSTALL_LIBDIR})

# vcol.h includes "utils/utils.h" and "db/db.h", which includes the other two
install(FILES vcol/src/vcol/utils/utils.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils)
install(FILES vcol/src/vcol/db/db.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db)
install(FILES vcol/src/vcol/db/sql/sql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/sql)
install(FILES vcol/src/vcol/db/nosql/nosql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/nosql)
# what the library writes into a log, for programs that ask for it; vcol.h does not include them
install(FILES vcol/src/vcol/logging/logging.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging)
install(FILES vcol/src/vcol/logging/audit/audit.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging/audit)
install(FILES vcol/src/vcol/logging/crash/crash.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging/crash)
# what the Go and Rust packages call; vcol.h does not include them
install(FILES vcol/src/vcol/porting/logport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting)
install(FILES vcol/src/vcol/workers/workport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/workers)
install(FILES vcol/src/vcol/porting/golang/goport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/golang)
install(FILES vcol/src/vcol/porting/rust/rsport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/rust)

install(EXPORT vcolTargets
    FILE vcolTargets.cmake
    NAMESPACE vcol::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vcol
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/vcolConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/vcolConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/vcol
)

install(FILES "${CMAKE_CURRENT_BINARY_DIR}/vcol.pc"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig
)

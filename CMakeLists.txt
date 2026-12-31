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
# One folder Vcol/ with the programs, LICENSE, NOTICE, README.md and config/ side by side (.dmp/design/install-folder.md): cmake --install build --prefix ~/Vcol
option(VCOL_FOLDER "Install as one folder: programs, licence and config/ side by side" OFF)
if(VCOL_FOLDER)
    set(CMAKE_INSTALL_BINDIR ".")
endif()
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

set(VCOL_SOURCES vcol/src/backend/vcol.c)
set(VCOL_PUBLIC_HEADER vcol/src/backend/vcol.h)

# the reader in Rust that every file from others goes through first (w5set_open_safe)
find_program(CARGO cargo HINTS "$ENV{HOME}/.cargo/bin" "$ENV{USERPROFILE}/.cargo/bin" REQUIRED)
set(VCOL_RUST_TARGET "" CACHE STRING "Rust target, when it is not that of cargo")
if(MINGW AND NOT VCOL_RUST_TARGET)
    set(VCOL_RUST_TARGET x86_64-pc-windows-gnu)
endif()
set(VCOL_SAFE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vcol/src/backend/_safe")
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
file(GLOB VCOL_SAFE_SOURCES CONFIGURE_DEPENDS "${VCOL_SAFE_DIR}/src/*.rs" "${VCOL_SAFE_DIR}/ffi/src/*.rs" "${VCOL_SAFE_DIR}/addons/src/*.rs" "${VCOL_SAFE_DIR}/addons/Cargo.toml" "${VCOL_SAFE_DIR}/Cargo.*" "${VCOL_SAFE_DIR}/ffi/Cargo.toml")
add_custom_command(OUTPUT "${VCOL_SAFE_LIB}" COMMAND ${CARGO} ${VCOL_SAFE_ARGS} DEPENDS ${VCOL_SAFE_SOURCES} VERBATIM)
# not named vcol_safe_ffi: the installed package would take the name of the library for this target
add_custom_target(vcol_safe_build DEPENDS "${VCOL_SAFE_LIB}")

get_filename_component(VCOL_SAFE_NAME "${VCOL_SAFE_LIB}" NAME)
set(VCOL_LINK_LIBS
    $<BUILD_INTERFACE:${VCOL_SAFE_LIB}>
    $<INSTALL_INTERFACE:$<INSTALL_PREFIX>/${CMAKE_INSTALL_LIBDIR}/${VCOL_SAFE_NAME}>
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
if(APPLE)
    list(APPEND VCOL_LINK_LIBS "-framework CoreServices" "-framework Security")
endif()
if(WIN32)
    list(APPEND VCOL_LINK_LIBS advapi32 ws2_32 userenv ntdll dbghelp synchronization bcrypt crypt32 shell32 ole32 uuid)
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
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/vcol/src/backend>
            $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
        PRIVATE
            ${ZSTD_INCLUDE_DIR}
    )
    target_link_libraries(${tgt} PRIVATE ${VCOL_LINK_LIBS})
    target_compile_definitions(${tgt} PRIVATE VCOL_SAFE_RUST)
    add_dependencies(${tgt} vcol_safe_build)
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

# the programs for a terminal, with the library inside. db/cli is the program for queries: vcol-query, and a part of vcol
if(VCOL_BUILD_CLI)
    add_library(vcol_cli_parts OBJECT vcol/src/backend/db/cli/cli.c ${VCOL_SOURCES})
    add_executable(vcol_cli vcol/src/backend/cmd/cmd.c $<TARGET_OBJECTS:vcol_cli_parts>)
    add_executable(vcol_query vcol/src/backend/db/cli/main.c $<TARGET_OBJECTS:vcol_cli_parts>)
    set_target_properties(vcol_cli PROPERTIES OUTPUT_NAME vcol)
    set_target_properties(vcol_query PROPERTIES OUTPUT_NAME vcol-query)
    foreach(t vcol_cli_parts vcol_cli vcol_query)
        target_include_directories(${t} PRIVATE vcol/src/backend ${ZSTD_INCLUDE_DIR})
        target_compile_definitions(${t} PRIVATE VCOL_SAFE_RUST)
        if(MSVC)
            target_compile_options(${t} PRIVATE /W3 /fp:precise)
        else()
            target_compile_options(${t} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off ${VCOL_HARD})
        endif()
    endforeach()
    if(WIN32 AND NOT MSVC)
        enable_language(RC)
    endif()
    foreach(t vcol_cli vcol_query)
        target_link_libraries(${t} PRIVATE ${VCOL_LINK_LIBS})
        add_dependencies(${t} vcol_safe_build)
        if(WIN32)
            target_link_libraries(${t} PRIVATE shell32)
            if(NOT MSVC)
                target_sources(${t} PRIVATE vcol/src/backend/cmd.rc)
            endif()
        endif()
        set_target_properties(${t} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/bin")
        install(TARGETS ${t} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    endforeach()
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -lm -ldl -lpthread")
elseif(WIN32)
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -ladvapi32 -lws2_32 -luserenv -lntdll -ldbghelp -lsynchronization -lbcrypt -lcrypt32 -lshell32 -lole32 -luuid")
elseif(APPLE)
    set(VCOL_PC_LIBS_PRIVATE "-lvcol_safe_ffi -lzstd -lcrypto -lz -lm -lpthread -framework CoreServices -framework Security")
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

if(VCOL_FOLDER)
    install(FILES LICENSE NOTICE README.md DESTINATION .)
    # config/ with its files, empty at first, and the two lists of what may start; one that is there is never written over (vcol setup does the same)
    install(CODE "set(_lists \"${CMAKE_CURRENT_SOURCE_DIR}/vcol/src/backend/_safe/addons/lists\")")
    install(CODE [[
        set(_c "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/config")
        file(MAKE_DIRECTORY "${_c}/links")
        if(NOT CMAKE_HOST_WIN32)
            execute_process(COMMAND chmod 700 "${_c}" "${_c}/links")
        endif()
        foreach(_f settings.json commands.json addon.json allowlist.json denylist.json)
            if(NOT EXISTS "${_c}/${_f}")
                if(EXISTS "${_lists}/${_f}")
                    configure_file("${_lists}/${_f}" "${_c}/${_f}" COPYONLY)
                elseif(_f STREQUAL "addon.json")
                    file(WRITE "${_c}/${_f}" "{
  "version": 1,
  "addons": []
}
")
                else()
                    file(WRITE "${_c}/${_f}" "{
  "version": 1
}
")
                endif()
                if(NOT CMAKE_HOST_WIN32)
                    execute_process(COMMAND chmod 600 "${_c}/${_f}")
                endif()
                message(STATUS "Made: ${_c}/${_f}")
            else()
                message(STATUS "Kept: ${_c}/${_f}")
            endif()
        endforeach()
    ]])
endif()

# vcol.h includes "utils/utils.h" and "db/db.h", which includes the other two
install(FILES vcol/src/backend/utils/utils.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils)
install(FILES vcol/src/backend/db/db.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db)
install(FILES vcol/src/backend/db/sql/sql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/sql)
install(FILES vcol/src/backend/db/nosql/nosql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/nosql)
# what the library writes into a log, for programs that ask for it; vcol.h does not include them
install(FILES vcol/src/backend/logging/logging.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging)
install(FILES vcol/src/backend/logging/audit/audit.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging/audit)
install(FILES vcol/src/backend/logging/crash/crash.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/logging/crash)
# what the Go and Rust packages call; vcol.h does not include them
install(FILES vcol/src/backend/porting/tools/archive/archive.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/tools/archive)
install(FILES vcol/src/backend/porting/tools/fs/fs.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/tools/fs)
install(FILES vcol/src/backend/porting/tools/logs/logs.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/tools/logs)
install(FILES vcol/src/backend/porting/tools/connect/connect.h vcol/src/backend/porting/tools/connect/parts.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/tools/connect)
install(FILES vcol/src/backend/porting/tools/version/version.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/tools/version)
install(FILES vcol/src/backend/workers/workport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/workers)
install(FILES vcol/src/backend/utils/blocks/blocks.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/blocks)
install(FILES vcol/src/backend/utils/dataset/dataset.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/dataset)
install(FILES vcol/src/backend/utils/config/config.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/config)
install(FILES vcol/src/backend/utils/notes/notes.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/notes)
install(FILES vcol/src/backend/utils/filelog/filelog.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/filelog)
install(FILES vcol/src/backend/utils/identity/identity.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/identity)
install(FILES vcol/src/backend/utils/autosave/autosave.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/autosave)
install(FILES vcol/src/backend/utils/viewing/viewing.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewing)
install(FILES vcol/src/backend/utils/viewers/regex/regex.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/regex)
install(FILES vcol/src/backend/utils/viewers/linker.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers)
install(FILES vcol/src/backend/utils/viewers/md/md.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/md)
install(FILES vcol/src/backend/utils/viewers/hex/hex.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/hex)
install(FILES vcol/src/backend/utils/viewers/text/text.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/text)
install(FILES vcol/src/backend/utils/viewers/docx/docx.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/docx)
install(FILES vcol/src/backend/utils/viewers/pdf/pdf.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/pdf)
install(FILES vcol/src/backend/utils/viewers/data/data.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/data)
install(FILES vcol/src/backend/utils/viewers/media/media.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/media)
install(FILES vcol/src/backend/utils/viewers/viewers.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers)
install(FILES vcol/src/backend/utils/viewers/external/external.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/external)
install(FILES vcol/src/backend/utils/viewers/external/libreoffice/libreoffice.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/external/libreoffice)
install(FILES vcol/src/backend/utils/viewers/external/ffmpeg/ffmpeg.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/viewers/external/ffmpeg)
install(FILES vcol/src/backend/utils/versioning/external/external.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/versioning/external)
install(FILES vcol/src/backend/utils/versioning/external/git/git.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/versioning/external/git)
install(FILES vcol/src/backend/utils/package/package.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/package)
install(FILES vcol/src/backend/utils/nested/nested.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/nested)
install(FILES vcol/src/backend/utils/partitions/sets.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils/partitions)
install(FILES vcol/src/backend/db/tables.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db)
install(FILES vcol/src/backend/porting/golang/goport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/golang)
install(FILES vcol/src/backend/porting/rust/rsport.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/porting/rust)

# the licences have to go along with every copy
install(FILES LICENSE NOTICE DESTINATION ${CMAKE_INSTALL_DOCDIR})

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

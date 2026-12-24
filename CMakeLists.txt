cmake_minimum_required(VERSION 3.16)
project(vcol VERSION 0.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(VCOL_BUILD_SHARED "Build shared libvcol library" ON)
option(VCOL_BUILD_STATIC "Build static libvcol library" ON)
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

set(VCOL_LINK_LIBS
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
    list(APPEND VCOL_LINK_LIBS advapi32)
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
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W3 /fp:precise)
    else()
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -ffp-contract=off)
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

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(VCOL_PC_LIBS_PRIVATE "-lzstd -lcrypto -lz -lm -ldl -lpthread")
elseif(WIN32)
    set(VCOL_PC_LIBS_PRIVATE "-lzstd -lcrypto -lz -ladvapi32")
else()
    set(VCOL_PC_LIBS_PRIVATE "-lzstd -lcrypto -lz -lm -lpthread")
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

# vcol.h includes "utils/utils.h" and "db/db.h", which includes the other two
install(FILES vcol/src/vcol/utils/utils.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/utils)
install(FILES vcol/src/vcol/db/db.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db)
install(FILES vcol/src/vcol/db/sql/sql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/sql)
install(FILES vcol/src/vcol/db/nosql/nosql.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/db/nosql)
# what the Go and Rust packages call; vcol.h does not include them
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

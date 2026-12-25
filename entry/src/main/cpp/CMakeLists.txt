cmake_minimum_required(VERSION 3.16)
project(harmosail_entry LANGUAGES C CXX)
add_subdirectory(../../../../native harmosail-runtime)
set(root "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")
set(rom_sources
    rom_bridge.cpp
    rom/ota_import.cpp
    third_party/xz/xz_crc32.c
    third_party/xz/xz_crc64.c
    third_party/xz/xz_sha256.c
    third_party/xz/xz_dec_stream.c
    third_party/xz/xz_dec_lzma2.c
    third_party/xz/xz_dec_bcj.c
    third_party/bzip2/blocksort.c
    third_party/bzip2/huffman.c
    third_party/bzip2/crctable.c
    third_party/bzip2/randtable.c
    third_party/bzip2/compress.c
    third_party/bzip2/decompress.c
    third_party/bzip2/bzlib.c)
set_source_files_properties(
    third_party/xz/xz_crc32.c third_party/xz/xz_crc64.c third_party/xz/xz_sha256.c
    third_party/xz/xz_dec_stream.c third_party/xz/xz_dec_lzma2.c third_party/xz/xz_dec_bcj.c
    PROPERTIES COMPILE_DEFINITIONS "XZ_USE_SHA256=1;XZ_DEC_ANY_CHECK=1")

add_library(harmosail SHARED bridge.cpp uml_bridge.cpp terminal_bridge.cpp ${rom_sources}
    "${root}/native/graphics/guest_frame_surface.cpp")
target_include_directories(harmosail PRIVATE "${root}/native/graphics"
    "${CMAKE_CURRENT_SOURCE_DIR}/rom"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/xz"
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/bzip2")
target_link_libraries(harmosail PRIVATE harmosail_runtime harmosail_console libace_napi.z.so libnative_window.so z)

file(GLOB boot_object CONFIGURE_DEPENDS "${root}/.work/uml-sdk/uml-boot.o")
if(boot_object)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${boot_object}")
    file(SHA256 "${boot_object}" boot_sha256)
    target_sources(harmosail PRIVATE "${root}/native/runtime/uml_boot.cpp" ${boot_object})
    target_compile_definitions(harmosail PRIVATE HARMOSAIL_HAS_UML=1 HARMOSAIL_UML_SHA256="${boot_sha256}")
    target_link_options(harmosail PRIVATE -Wl,-Bsymbolic -Wl,-z,defs)
endif()

file(GLOB native_linux CONFIGURE_DEPENDS "${root}/entry/libs/arm64-v8a/libharmosail_linux.so")
if(native_linux)
    target_compile_definitions(harmosail PRIVATE HARMOSAIL_NATIVE_LINUX=1)
endif()

file(GLOB native_android CONFIGURE_DEPENDS "${root}/entry/libs/arm64-v8a/libharmosail_android.so")
if(native_android)
    target_compile_definitions(harmosail PRIVATE HARMOSAIL_NATIVE_ANDROID=1)
endif()

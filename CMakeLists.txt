cmake_minimum_required(VERSION 3.20)
project(pocketlinux C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Core user-space Linux runtime (seccomp-BPF + freestanding SIGSYS + ELF loader + fakeroot + SysV SHM).
set(PLX_RUNTIME_SOURCES
  runtime/src/main.cpp
  runtime/src/seccomp.cpp
  runtime/src/dispatch.cpp
  runtime/src/path.cpp
  runtime/src/fakeroot.cpp
  runtime/src/sysvshm.cpp
  runtime/src/elf_loader.cpp
)
add_executable(pocketlinux ${PLX_RUNTIME_SOURCES})

# Freestanding-safe flags for files called inside on_sigsys (where guest TLS is active).
set(PLX_FREESTANDING_SOURCES
  runtime/src/dispatch.cpp
  runtime/src/path.cpp
  runtime/src/fakeroot.cpp
  runtime/src/sysvshm.cpp
  runtime/src/elf_loader.cpp
)
set_source_files_properties(${PLX_FREESTANDING_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-fno-stack-protector;-fno-exceptions;-fno-rtti;-fno-asynchronous-unwind-tables"
)

target_compile_options(pocketlinux PRIVATE
  -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-rtti -fno-exceptions
)

# Host Wayland bridge + session supervisor (normal Bionic/glibc process, no seccomp).
add_executable(pocketlinux_host
  display/main.cpp
  display/link_server.cpp
  display/wl_server.cpp
  display/xwayland_auth.cpp
)
target_include_directories(pocketlinux_host PRIVATE display)
target_compile_options(pocketlinux_host PRIVATE
  -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-rtti -fno-exceptions
)

# Streaming rootfs archive extractor (.tar.zst / .tar.gz / .tar) with SHA-256 and user.plx.stat xattr.
add_executable(plxsetup
  setup/main.cpp
  setup/third_party/zstddeclib.c
)
target_include_directories(plxsetup PRIVATE setup setup/third_party)
set_source_files_properties(setup/third_party/zstddeclib.c PROPERTIES
  COMPILE_OPTIONS "-Wno-unused-function;-Wno-unused-parameter;-Wno-sign-compare"
)
target_compile_options(plxsetup PRIVATE
  -Wall -Wextra -Wno-unused-parameter $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti;-fno-exceptions>
)
target_link_libraries(plxsetup PRIVATE z)

if(ANDROID)
  add_library(plxframe SHARED display/frame.c)
  target_link_libraries(plxframe PRIVATE jnigraphics)
  target_compile_options(plxframe PRIVATE -Wall -Wextra)

  # Keep the runtime clear of guest ET_EXEC images. The emulator's
  # x86_64 Bionic uses signed 32-bit displacements to weak symbols.
  set(PLX_IMAGE_BASE 0x1F00000000)
  if(ANDROID_ABI STREQUAL "x86_64")
    set(PLX_IMAGE_BASE 0x60000000)
  endif()
  target_link_options(pocketlinux PRIVATE -static -nostdlib++ -Wl,-z,noexecstack -Wl,--image-base=${PLX_IMAGE_BASE})
  target_link_options(pocketlinux_host PRIVATE -static-libstdc++)
  target_link_options(plxsetup PRIVATE -static-libstdc++)

  # Shared Vulkan ICD bridge components (reused from PocketNT v0.2.5).
  add_library(pntvk_bridge STATIC
    driver/vulkan/server_dispatch.cpp
    driver/vulkan/daemon_loop.cpp
    driver/vulkan/icd_client.cpp)
  target_compile_options(pntvk_bridge PRIVATE -Wall -Wextra -Wno-unused-parameter -fno-rtti)

  # Standalone Vulkan ICD daemon (Android 10+ / API 29+).
  add_executable(pntvk driver/vulkan/main.cpp driver/vulkan/triangle.cpp)
  target_compile_options(pntvk PRIVATE --target=aarch64-linux-android29
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -fno-rtti)
  target_link_options(pntvk PRIVATE --target=aarch64-linux-android29 -static-libstdc++)
  target_link_libraries(pntvk PRIVATE pntvk_bridge vulkan)

  # Standalone OpenGL ES 3.x probe daemon (Android 10 / API 29+).
  add_executable(pntgl driver/gl/main.cpp driver/gl/glsl_es.cpp)
  target_compile_options(pntgl PRIVATE --target=aarch64-linux-android29
    -Wall -Wextra -Wno-unused-parameter -fno-rtti)
  target_link_options(pntgl PRIVATE --target=aarch64-linux-android29 -static-libstdc++)
  target_link_libraries(pntgl PRIVATE EGL GLESv3)

  # Android AAudio mixer daemon (reused from PocketNT v0.2.5, sound.hpp ABI).
  add_executable(pntsound driver/sound/main.cpp)
  target_compile_options(pntsound PRIVATE -Wall -Wextra)
  target_link_options(pntsound PRIVATE -static-libstdc++)
  target_link_libraries(pntsound PRIVATE aaudio log)
else()
  # Static PIE keeps the Linux runner away from ET_EXEC guest images on both
  # architectures. GNU ld on Ubuntu ARM64 does not support LLD's --image-base.
  target_compile_options(pocketlinux PRIVATE -fPIE)
  target_link_options(pocketlinux PRIVATE -static-pie -nostdlib++ -Wl,-z,noexecstack)
endif()

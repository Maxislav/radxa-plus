# Кросс-компиляция под Radxa Zero 3E (aarch64 Linux) на x86-хосте.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(CMAKE_C_COMPILER   aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)

# Корень с arm64-библиотеками GStreamer/glib: по умолчанию ./sysroot/root (см. fetch-gst-sysroot.sh),
# либо любой другой каталог через -DRADXA_GST_ROOT=...
if (NOT RADXA_GST_ROOT)
    set(RADXA_GST_ROOT "${CMAKE_CURRENT_LIST_DIR}/sysroot/root")
endif()

if (EXISTS "${RADXA_GST_ROOT}/usr/lib/aarch64-linux-gnu/pkgconfig")
    # pkg-config добавит префикс корня к -I/-L; компилятор остаётся со своей libc/libstdc++
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${RADXA_GST_ROOT}")
    set(ENV{PKG_CONFIG_LIBDIR} "${RADXA_GST_ROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${RADXA_GST_ROOT}/usr/share/pkgconfig")
    # линковщику нужно находить зависимости самих .so (libglib -> libpcre2 и т.д.)
    set(CMAKE_EXE_LINKER_FLAGS_INIT
        "-Wl,-rpath-link,${RADXA_GST_ROOT}/usr/lib/aarch64-linux-gnu -Wl,-rpath-link,${RADXA_GST_ROOT}/lib/aarch64-linux-gnu")
else()
    # arm64-пакеты, установленные в систему (multiarch)
    set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/aarch64-linux-gnu/pkgconfig:/usr/share/pkgconfig")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)

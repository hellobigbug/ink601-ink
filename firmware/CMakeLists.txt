# CMakeLists.txt —— INK601「墨芯」固件骨架
#
# 这个文件是给「有 CMake 的环境」准备的入口：目标环境本身没有 cmake，
# 日常构建请直接用 tools/host_build.ps1 / tools/host_build.sh / tools/arm_build.ps1。
# 保留 CMake 是为了让它在有工具链的 CI 上一条命令跑完主机测试 + 交叉编译，
# 同时把「哪些文件属于固件、哪些只属于主机」这件事写成机器可读的真源，
# 避免脚本和 CMake 各维护一份清单而逐渐分叉。
#
# 用法：
#   cmake -S . -B build/cmake-host -DINK_ENABLE_TESTS=ON
#   cmake --build build/cmake-host && ctest --test-dir build/cmake-host --output-on-failure
#
#   cmake -S . -B build/cmake-arm -DINK_TARGET=ON -DINK_ENABLE_TESTS=OFF
#   cmake --build build/cmake-arm

cmake_minimum_required(VERSION 3.16)
project(ink601 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
# 不开 GNU 扩展：固件里不该出现 typeof / 零长数组 / 语句表达式这类
# 换编译器就编不过的东西。
set(CMAKE_C_EXTENSIONS OFF)

option(INK_ENABLE_TESTS "构建并注册主机单元测试" ON)
option(INK_TARGET "交叉编译到 SF32LB52x（thumb-freestanding-eabihf / Cortex-M33）" OFF)
option(INK_HOST_MAIN "主机分支也给 src/main.c 定义 main()" OFF)

# ---- 源清单 ----
# 显式枚举而不是 GLOB：GLOB 在新增文件后不会自动重新 configure，
# 「加了 .c 却没编进去」是这种坑最常见的死法。
set(INK_SVC_SOURCES
    src/svc/svc_ble.c
    src/svc/svc_canvas.c
    src/svc/svc_crc.c
    src/svc/svc_event.c
    src/svc/svc_font.c
    src/svc/svc_fs.c
    src/svc/svc_input.c
    src/svc/svc_layout.c
    src/svc/svc_layout_style.c
    src/svc/svc_meta.c
    src/svc/svc_meta_layout.c
    src/svc/svc_nvm.c
    src/svc/svc_ota.c
    src/svc/svc_power.c
    src/svc/svc_refresh.c
    src/svc/svc_sec.c
    src/svc/svc_text.c
    src/svc/svc_waveform.c
)

set(INK_DRV_SOURCES
    src/drv/drv_battery.c
    src/drv/drv_charger.c
    src/drv/drv_epd.c
    src/drv/drv_frontlight.c
    src/drv/drv_misc.c
    src/drv/drv_touch.c
)

set(INK_UI_SOURCES
    src/ui/ui_theme.c
    src/ui/ui_widget.c
    src/ui/ui_scene.c
    src/ui/ui_quick_panel.c
)

set(INK_APP_SOURCES
    src/app/app_table.c
    src/app/app_reader.c
    src/app/app_reader_style.c
    src/app/app_library.c
    src/app/app_library_adr18.c
    src/app/app_lockscreen.c
    src/app/app_home.c
    src/app/app_settings.c
    src/app/app_settings_ext.c
    src/app/app_backup.c
    src/app/app_rescue.c
    src/app/app_calc.c
    src/app/app_small.c
    src/app/app_small_ui.c
)

set(INK_HAL_SOURCES
    src/hal/hal_host.c
    src/hal/hal_sf32lb52x.c
)

set(INK_BOOT_SOURCES
    src/boot/startup.c
)

# hal_host.c 与 hal_sf32lb52x.c 各自被 INK_HOST / INK_TARGET_SF32 宏包住，
# 两个都编进同一个目标没问题：未命中的那个只剩注释和空翻译单元。
set(INK_FIRMWARE_SOURCES
    src/main.c
    ${INK_BOOT_SOURCES}
    ${INK_HAL_SOURCES}
    ${INK_DRV_SOURCES}
    ${INK_SVC_SOURCES}
    ${INK_UI_SOURCES}
    ${INK_APP_SOURCES}
)

# ---- 清单漂移守卫 ----
# 上面是手写清单，CMake 只会报「列了但文件不存在」，不会报「新增了文件却没列」。
# 后者更危险：文件静静躺在树里，host_build / arm_build 用 find 能编进去，
# CMake 目标里却没有，两条构建路径编出不同的固件。这里在 configure 期就喊出来。
file(GLOB_RECURSE _ink_on_disk
     LIST_DIRECTORIES false
     RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
     src/*.c)
foreach(_f IN LISTS _ink_on_disk)
    if(NOT _f IN_LIST INK_FIRMWARE_SOURCES)
        message(WARNING "CMake 清单漏了 ${_f}：它会被 tools/ 脚本编进去，但不在本目标里。")
    endif()
endforeach()
list(LENGTH INK_FIRMWARE_SOURCES _ink_listed)
list(LENGTH _ink_on_disk _ink_disk)
message(STATUS "ink601 源清单：CMake 列 ${_ink_listed} 个，磁盘上 ${_ink_disk} 个")

set(INK_TEST_SOURCES
    tests/test_main.c
    tests/test_svc.c
    tests/test_layout.c
    tests/test_sys.c
    tests/test_store.c
    tests/test_app.c
    tests/test_theme.c
    tests/test_rescue.c
    tests/test_adr17_18.c
    tests/test_adr19_23.c
    tests/test_adr20.c
    tests/test_adr21_22.c
)

# ---- 固件静态库 ----
add_library(ink601_fw STATIC ${INK_FIRMWARE_SOURCES})
target_include_directories(ink601_fw PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# -Wall -Wextra 是硬要求而不是建议：骨架阶段放过一个未使用变量，
# 后面就是「这个警告到底是我引入的还是本来就有的」这种查不清的问题。
target_compile_options(ink601_fw PRIVATE -Wall -Wextra)

if(INK_TARGET)
    # 交叉编译：只到 .o / 静态库为止。链接需要厂商 SDK 的 mbedtls（svc_sec.c 里
    # mbedtls_ecdsa_verify 是 extern）、EZIP deflate 与 LCDC 绑定，本仓库不含。
    # 链接脚本见 src/linker/sf32lb52x_nand.ld，接上 SDK 后直接 -T 即可。
    target_compile_definitions(ink601_fw PUBLIC INK_TARGET_SF32)
    target_compile_options(ink601_fw PRIVATE
        -target thumb-freestanding-eabihf
        -mcpu=cortex_m33
        -ffreestanding
    )
    set_target_properties(ink601_fw PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/arm
        OUTPUT_NAME ink601
    )
else()
    target_compile_definitions(ink601_fw PUBLIC INK_HOST)
    if(INK_HOST_MAIN)
        # 默认不定义：主机测试里 tests/test_main.c 已经提供了 main()，
        # 两个 main 会撞符号。只有单独跑固件冒烟时才打开。
        target_compile_definitions(ink601_fw PUBLIC INK_HOST_MAIN)
    endif()
endif()

# ---- 主机单元测试 ----
if(INK_ENABLE_TESTS AND NOT INK_TARGET)
    enable_testing()

    add_executable(ink601_tests ${INK_TEST_SOURCES})
    target_link_libraries(ink601_tests PRIVATE ink601_fw)
    # test_framework.h / test_all.h 是 tests/ 下的同目录包含。
    target_include_directories(ink601_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    target_compile_options(ink601_tests PRIVATE -Wall -Wextra)

    # 用例全在一次进程里跑完，退出码即结论（0 = 全部 PASS）。
    add_test(NAME ink601_unit_tests COMMAND ink601_tests)
endif()

# ---- 固件镜像 ----
# 目标分支只产出静态库；下面这个自定义目标留作接入 SDK 后的链接入口，
# 现在不参与默认构建（ALL 之外），避免在缺 SDK 的环境里每次都失败。
if(INK_TARGET)
    add_custom_target(ink601_image
        COMMAND ${CMAKE_C_COMPILER}
                -target thumb-freestanding-eabihf -mcpu=cortex_m33
                -nostdlib -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/src/linker/sf32lb52x_nand.ld
                -o ${CMAKE_BINARY_DIR}/ink601.elf
                $<TARGET_FILE:ink601_fw>
        DEPENDS ink601_fw
        COMMENT "链接 ink601.elf（需要厂商 SDK 提供 mbedtls / EZIP / LCDC 符号）"
        VERBATIM
    )
endif()

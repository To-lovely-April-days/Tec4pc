# 触摸屏程序（C++ 重写）。两个程序：
#   tec_core  控制核心：连硬件、控温、跑序列、记数据、对外开 TCP。没有界面
#   tec_hmi   界面：LVGL 画，经本机 TCP 连控制核心（和 PC 工作站同一套协议）
# 界面崩了重启界面就行，控温不受影响——所以拆成两个程序。
cmake_minimum_required(VERSION 3.20)
project(tec_hmi_cpp LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  # 运行库静态链进去：装到现场那台干净的机器上不用另外装「VC++ 运行库」，拷过去就能跑。
  # 跨模块只传数字和只读指针，没有「这边分配那边释放」，所以静态运行库是安全的
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  add_compile_options(/W4 /utf-8)      # 源码里有中文注释和中文字符串，按 UTF-8 读
  # NOMINMAX：Windows 的头文件会把 min / max 定义成宏，把 std::min / std::max 弄坏（LVGL 的窗口驱动会把 windows.h 带进来）
  # _CRT_SECURE_NO_WARNINGS：不要为 fopen、getenv 这些标准函数报「不安全」的警告
  add_compile_definitions(NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

# 加密用的 mbedTLS（Apache-2.0，整份源码在 third_party 里，不用另外装东西）。
# 只有控制核心用它：对外那个 TCP 口上，PC 过来的连接走 TLS，设备拿自签证书证明「我就是这台」。
# 界面程序不碰它——界面是本机连本机，走明文，省得把一个加密库拖进触摸屏那两个产物里。
# 库里 109 个 .c 全编：用不到的那些自己被 mbedtls_config.h 里的开关关成空文件，不会进最后的程序。
# 警告全关：第三方代码，/W4 下几百条提示会把我们自己的警告淹掉（和 LVGL 一个处理）。
set(MBEDTLS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mbedtls-3.6.8)
if(NOT EXISTS ${MBEDTLS_DIR}/library/ssl_tls.c)
  # 这个不像 LVGL 可以缺（缺 LVGL 只是不编界面）：对外那个口要用它加密，少了它编出来的核心不能用
  message(FATAL_ERROR "没找到 third_party/mbedtls-3.6.8（加密用的，下载方法见 Windows编译说明.txt 第二节）")
endif()
file(GLOB MBEDTLS_SRC ${MBEDTLS_DIR}/library/*.c)
add_library(mbedtls STATIC ${MBEDTLS_SRC})
target_include_directories(mbedtls PUBLIC ${MBEDTLS_DIR}/include PRIVATE ${MBEDTLS_DIR}/library)
if(MSVC)
  target_compile_options(mbedtls PRIVATE /W0)
else()
  target_compile_options(mbedtls PRIVATE -w)
endif()
if(WIN32)
  target_link_libraries(mbedtls PUBLIC bcrypt)      # 取随机数用系统的 BCryptGenRandom
endif()

# 核心库：不碰硬件、不碰界面的纯逻辑，在哪个系统上都能编、都能测
add_library(tec_core_lib STATIC
  core/control/outer_loop.cpp
  core/control/gain_table.cpp
  core/control/inner_loop.cpp
  core/control/heat_source_switch.cpp
  core/control/auto_tuner.cpp
  core/station/channel_controller.cpp
  core/station/reactor_hardware.cpp
  core/station/station.cpp
  core/sequence/sequence.cpp
  core/station/aux_runner.cpp
  core/station/aux_hardware.cpp
  core/data/run_recorder.cpp
  core/data/store.cpp
  core/data/drives.cpp
  core/data/event_log.cpp
  core/data/alarm_store.cpp
  core/data/user_store.cpp
  core/data/run_files.cpp
  core/sim/sim_hardware.cpp
  core/app/core_app.cpp
  core/app/core_events.cpp
  core/app/core_auth.cpp
  net/tcp_server.cpp
  net/tls.cpp
  net/net_config.cpp
  core/app/real_devices.cpp
  core/app/port_scan.cpp
  io/modbus_rtu.cpp
  io/serial_ports.cpp
  drivers/rd105.cpp
  drivers/io8r.cpp
  drivers/chiller.cpp
  drivers/yudian.cpp
  drivers/bht_ph.cpp
  drivers/aqmd.cpp
  drivers/feed.cpp
)
target_include_directories(tec_core_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(tec_core_lib PRIVATE mbedtls)
if(WIN32)
  target_sources(tec_core_lib PRIVATE io/win_serial.cpp)   # 真串口只有 Windows 版
  # wlanapi：搜 WiFi、连、忘（不解析 netsh 打出来的字，中文系统上那些标题全变）
  # iphlpapi：读网口状态和地址
  target_link_libraries(tec_core_lib PUBLIC ws2_32 setupapi wlanapi iphlpapi)   # setupapi：列串口时要拿设备管理器里的名字和 USB 实例 ID
endif()

# 控制核心主程序
add_executable(tec_core apps/tec_core/main.cpp)
# 出厂增益表拷到程序旁边：PC 工作站启动本机控制核心时，第一次从这里拷一份到数据目录里用
add_custom_command(TARGET tec_core POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv $<TARGET_FILE_DIR:tec_core>/gain-table.csv)
target_link_libraries(tec_core PRIVATE tec_core_lib)
# 以管理员身份启动（用户 2026-11-30 定的）。改网口地址、开关无线网卡走的是 netsh，
# 不是管理员会被系统直接拒掉；带上这份清单，双击就弹一次 UAC，不用人每次去右键「以管理员身份运行」。
# 界面程序 tec_hmi 不要这个——它不碰网络设置，只是把命令发给控制核心
if(WIN32 AND MSVC)
  set_target_properties(tec_core PROPERTIES
    LINK_FLAGS "/MANIFESTUAC:\"level='requireAdministrator' uiAccess='false'\"")
endif()
# 开机自启动的脚本拷到程序旁边：它们按「自己在哪个文件夹」找 tec_core.exe / tec_hmi.exe，
# 所以必须和程序放在一起，双击 install-autostart.bat 就装好（见 apps/windows/autostart.ps1 开头的说明）
if(WIN32)
  foreach(f install-autostart.bat uninstall-autostart.bat autostart.ps1)
    add_custom_command(TARGET tec_core POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_SOURCE_DIR}/apps/windows/${f} $<TARGET_FILE_DIR:tec_core>/${f})
  endforeach()
endif()

# 界面程序。LVGL 整个源码目录编成一个库（用到哪些部件由 ui/lv_conf.h 定）；
# 页面代码 ui/gen/pages_1.inc 是从设计稿生成好的、和图片字体一起在仓库里，这里不用再生成。
# Windows 上会真的开窗口、收触摸；别的系统上编出来的是不开窗口、只出图的版本（开发自查用）。
set(LVGL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl-9.2.2)
if(EXISTS ${LVGL_DIR}/lvgl.h)
  file(GLOB_RECURSE LVGL_SRC ${LVGL_DIR}/src/*.c)
  add_library(lvgl STATIC ${LVGL_SRC})
  target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
  target_include_directories(lvgl PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/ui ${LVGL_DIR})
  if(MSVC)
    target_compile_options(lvgl PRIVATE /W0)
  else()
    target_compile_options(lvgl PRIVATE -w)
  endif()
  # 界面程序编两份：
  #   tec_hmi      按 1280×720 画，一个像素对一个像素。触摸屏（1280×720）和普通显示器用这个
  #   tec_hmi_2x   同一套界面按 2 倍画（2560×1440），字和线都是按大尺寸现画的、不是放大出来的。4K 这类高分屏上要清楚就用它
  foreach(sc 1 2)
    if(sc EQUAL 1)
      set(t tec_hmi)
    else()
      set(t tec_hmi_2x)
    endif()
    add_executable(${t} ui/src/main.cpp ui/src/ui_kit.cpp net/tcp_server.cpp net/tls.cpp)
    target_compile_definitions(${t} PRIVATE UI_SCALE=${sc} PAGES_INC="../gen/pages_${sc}.inc")
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ui)
    target_link_libraries(${t} PRIVATE lvgl mbedtls)
    if(WIN32)
      target_link_libraries(${t} PRIVATE ws2_32)
    endif()
    if(MSVC)
      target_compile_options(${t} PRIVATE /bigobj)      # 生成的页面代码很长，一个文件里的段数会超过默认上限
      # 它是带窗口的程序：不要另外弹一个黑的命令行窗口出来（入口还是普通的 main）
      target_link_options(${t} PRIVATE /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup)
    else()
      target_compile_options(${t} PRIVATE -Wno-unused-function -Wno-unused-parameter)
    endif()
  endforeach()
  # 字体和图片拷到程序旁边：程序启动时按「自己旁边的 assets」找。
  # **只能有一处拷**：原来界面程序和界面库各挂一条 POST_BUILD 往同一个目录拷，并行编译时两边撞车，
  # 撞上的那个目标就没有产出——踩过两次，而且 CMake 报的是大写的 Error，在一堆输出里很容易漏看
  # 挂在界面程序上拷一次就够：三个产物在同一个输出目录。用它自己的 POST_BUILD、不另立一个目标——
  # 另立目标在 Visual Studio 那种「一个目标一个工程」的生成器上，改完 CMakeLists 第一次编可能还轮不到它
  # 挂在 tec_hmi 的 POST_BUILD 上有个坑：只改了 assets 里的文件（比如语言词表）而没动代码时，
  # 这个目标不重新链接，这条命令就不跑，程序旁边还是旧的 assets——改完词表编一遍，界面上还是老样子
  #（2026-11-25 踩过：英文都填好了，屏上一半还是中文）。所以单立一个 ALL 目标，每次编译都拷一遍。
  # 还是只有这一处在拷：三个产物在同一个输出目录，两处往同一个地方拷并行时会撞车
  add_custom_target(tec_hmi_assets ALL COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/ui/assets $<TARGET_FILE_DIR:tec_hmi>/assets)
  add_dependencies(tec_hmi_assets tec_hmi)
  add_dependencies(tec_hmi_2x tec_hmi_assets)

  # 同一套界面再编一份动态库：PC 工作站（C#）把它装进自己的窗口，点「手动控制面板」弹出来的就是它。
  # 和触摸屏上跑的是同一份代码，所以两边长得一模一样、改设计稿两边一起变（用户 2026-11-24 定的）。
  # 按 2 倍画（2560×1440）：PC 屏幕大，缩下去显示比放大清楚
  add_library(tec_hmi_core SHARED ui/src/main.cpp ui/src/ui_kit.cpp net/tcp_server.cpp net/tls.cpp)
  target_compile_definitions(tec_hmi_core PRIVATE UI_SCALE=2 PAGES_INC="../gen/pages_2.inc" TEC_HMI_LIB=1)
  target_include_directories(tec_hmi_core PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ui)
  target_link_libraries(tec_hmi_core PRIVATE lvgl mbedtls)
  set_target_properties(tec_hmi_core PROPERTIES C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden)
  if(WIN32)
    target_link_libraries(tec_hmi_core PRIVATE ws2_32)
  endif()
  if(MSVC)
    target_compile_options(tec_hmi_core PRIVATE /bigobj)
  else()
    target_compile_options(tec_hmi_core PRIVATE -Wno-unused-function -Wno-unused-parameter)
  endif()
  add_dependencies(tec_hmi_core tec_hmi_assets)      # 等它把 assets 拷好；也保证只有一处在拷，不会撞车

  # 打包：Visual Studio 里生成 INSTALL 这个工程（或者命令行 cmake --install build --prefix 某个目录），
  # 拷出来的就是能直接拿去装机的一份 —— 三个程序、字体、图片、语言词表、出厂增益表，一样不少。
  # 字体和图片必须跟着走：少了 assets，程序能起来但界面是一片灰（见 ui_kit.hpp 里 assets_ok 那段）
  install(TARGETS tec_hmi tec_hmi_2x tec_hmi_core RUNTIME DESTINATION . LIBRARY DESTINATION . ARCHIVE DESTINATION lib)
  install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/ui/assets/ DESTINATION assets)
else()
  message(STATUS "没找到 third_party/lvgl-9.2.2，这次不编界面程序 tec_hmi（下载方法见 README）")
endif()

install(TARGETS tec_core RUNTIME DESTINATION .)
install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv DESTINATION . RENAME gain-table.csv)
if(WIN32)
  install(FILES apps/windows/install-autostart.bat apps/windows/uninstall-autostart.bat apps/windows/autostart.ps1 DESTINATION .)
endif()

enable_testing()
add_executable(golden_outer tests/golden_outer.cpp)
target_link_libraries(golden_outer PRIVATE tec_core_lib)
file(GLOB GOLDEN_OUTER_CSV ${CMAKE_CURRENT_SOURCE_DIR}/testdata/golden_outer/*.csv)
add_test(NAME golden_outer COMMAND golden_outer ${GOLDEN_OUTER_CSV})

add_executable(golden_fast tests/golden_fast.cpp)
target_link_libraries(golden_fast PRIVATE tec_core_lib)
file(GLOB GOLDEN_FAST_CSV ${CMAKE_CURRENT_SOURCE_DIR}/testdata/golden_fast/*.csv)
add_test(NAME golden_fast COMMAND golden_fast ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv ${GOLDEN_FAST_CSV})

add_executable(golden_inner tests/golden_inner.cpp)
target_link_libraries(golden_inner PRIVATE tec_core_lib)
file(GLOB GOLDEN_INNER_CSV ${CMAKE_CURRENT_SOURCE_DIR}/testdata/golden_inner/*.csv)
add_test(NAME golden_inner COMMAND golden_inner ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv ${GOLDEN_INNER_CSV})

find_package(Threads REQUIRED)
target_link_libraries(tec_core_lib PUBLIC Threads::Threads)
add_executable(test_modbus tests/test_modbus.cpp)
target_link_libraries(test_modbus PRIVATE tec_core_lib)
add_test(NAME test_modbus COMMAND test_modbus)

add_executable(golden_switch tests/golden_switch.cpp)
target_link_libraries(golden_switch PRIVATE tec_core_lib)
file(GLOB GOLDEN_SWITCH_CSV ${CMAKE_CURRENT_SOURCE_DIR}/testdata/golden_switch/*.csv)
add_test(NAME golden_switch COMMAND golden_switch ${GOLDEN_SWITCH_CSV})

# 各设备协议层的测试：用假串口扮设备，核对发出去的帧和解析
foreach(t test_rd105 test_duo_devices test_aqmd test_feed test_station test_channel test_sequence test_aux test_recorder test_store)
  add_executable(${t} tests/${t}.cpp)
  target_link_libraries(${t} PRIVATE tec_core_lib)
  add_test(NAME ${t} COMMAND ${t})
endforeach()

add_executable(golden_channel tests/golden_channel.cpp)
target_link_libraries(golden_channel PRIVATE tec_core_lib)
file(GLOB GOLDEN_CHANNEL_CSV ${CMAKE_CURRENT_SOURCE_DIR}/testdata/golden_channel/*.csv)
add_test(NAME golden_channel COMMAND golden_channel ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv ${GOLDEN_CHANNEL_CSV})

add_executable(test_core_app tests/test_core_app.cpp)
target_link_libraries(test_core_app PRIVATE tec_core_lib)
add_test(NAME test_core_app COMMAND test_core_app ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

# PC 端（HTLab Helm）要靠的：记录文件下载、事件日志、报警存盘和稳定 key、设备名称。测试里要算 SHA-256 核对，直接连 mbedtls
add_executable(test_auth tests/test_auth.cpp)
target_link_libraries(test_auth PRIVATE tec_core_lib)
add_test(NAME test_auth COMMAND test_auth ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

add_executable(test_flow tests/test_flow.cpp)
target_link_libraries(test_flow PRIVATE tec_core_lib)
add_test(NAME test_flow COMMAND test_flow ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

add_executable(test_device_gaps tests/test_device_gaps.cpp)
target_link_libraries(test_device_gaps PRIVATE tec_core_lib mbedtls)
add_test(NAME test_device_gaps COMMAND test_device_gaps ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

# 「设置 → 网络」背后的东西：地址合法性、net.* 命令只收本机的、NetAgent 那个线程
add_executable(test_net_config tests/test_net_config.cpp)
target_link_libraries(test_net_config PRIVATE tec_core_lib)
add_test(NAME test_net_config COMMAND test_net_config ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

add_executable(test_hold_noise tests/test_hold_noise.cpp)
target_link_libraries(test_hold_noise PRIVATE tec_core_lib)
add_test(NAME test_hold_noise COMMAND test_hold_noise ${CMAKE_CURRENT_SOURCE_DIR}/testdata/probe-noise-oil.csv)

add_executable(test_easymax tests/test_easymax.cpp)
target_link_libraries(test_easymax PRIVATE tec_core_lib)
add_test(NAME test_easymax COMMAND test_easymax ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv)

add_executable(test_port_scan tests/test_port_scan.cpp)
target_link_libraries(test_port_scan PRIVATE tec_core_lib)
add_test(NAME test_port_scan COMMAND test_port_scan)

# 证书和加密连接：测试里要自己扮一台 PC（当 TLS 客户端），所以直接连 mbedtls
add_executable(test_tls tests/test_tls.cpp)
target_link_libraries(test_tls PRIVATE tec_core_lib mbedtls)
add_test(NAME test_tls COMMAND test_tls)

add_executable(test_auto_tuner tests/test_auto_tuner.cpp)
target_link_libraries(test_auto_tuner PRIVATE tec_core_lib)
add_test(NAME test_auto_tuner COMMAND test_auto_tuner ${CMAKE_CURRENT_SOURCE_DIR}/testdata/gain-table-run1110.csv ${CMAKE_CURRENT_SOURCE_DIR}/testdata/tune-oil-135.csv)

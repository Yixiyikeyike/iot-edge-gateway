# =========================================================
# Qt 上位机 —— 构建脚本
#
# 用 MinGW 工具链构建（和 Qt 安装里的 mingw_64 kit 对应）：
#   cmake -S . -B build -G "MinGW Makefiles" ^
#         -DCMAKE_PREFIX_PATH=E:/Qt/6.8.3/mingw_64
#   cmake --build build -j
#
# 产物：build/EdgeGatewayUpper.exe
# =========================================================
cmake_minimum_required(VERSION 3.16)

project(EdgeGatewayUpper LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Qt 的 moc/uic 自动处理（本项目没有 .ui 文件，只有 Q_OBJECT 需要 moc）
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

# 注意：这里没有加 WIN32 关键字，所以会带一个控制台窗口，
# 方便看到 qDebug 输出（调试用）。发布时加 WIN32 即可去掉控制台。
add_executable(EdgeGatewayUpper
    src/main.cpp
    src/mainwindow.cpp
    src/curvewidget.cpp
    src/apiclient.cpp
)

target_link_libraries(EdgeGatewayUpper PRIVATE
    Qt6::Widgets
    Qt6::Network
)

# 把源码目录里的资源（如果有）拷到可执行文件旁边
# 本项目没有图片资源，留着方便以后扩展
if(WIN32)
    set_target_properties(EdgeGatewayUpper PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
endif()

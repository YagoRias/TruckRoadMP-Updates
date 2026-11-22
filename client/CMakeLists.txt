cmake_minimum_required(VERSION 3.20)
# RC (Windows resource compiler) is required so the real TRUCKROAD MP brand
# mark can be embedded into the DLL as RCDATA - the DLL is injected into the
# ETS 2 / ATS folder where no asset directory can be relied on.
project(truckroad LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/utf-8)
else()
    add_compile_options(-finput-charset=UTF-8 -fexec-charset=UTF-8)
endif()

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/imgui/backends
    ${CMAKE_CURRENT_SOURCE_DIR}/deps/minhook/include
)

set(IMGUI_SOURCES
    deps/imgui/imgui.cpp
    deps/imgui/imgui_draw.cpp
    deps/imgui/imgui_tables.cpp
    deps/imgui/imgui_widgets.cpp
    deps/imgui/backends/imgui_impl_win32.cpp
    deps/imgui/backends/imgui_impl_dx11.cpp
)

set(MINHOOK_SOURCES
    deps/minhook/src/buffer.c
    deps/minhook/src/hook.c
    deps/minhook/src/trampoline.c
    deps/minhook/src/hde/hde64.c
)

set(CLIENT_SOURCES
    src/main.cpp
    src/hook.cpp
    src/gui.cpp
    src/lobby_ui.cpp
    src/net_client.cpp
    src/telemetry.cpp
    src/vehicle_manager.cpp
    src/voice_chat.cpp
    src/sii_injector.cpp
    src/sii_repair.cpp
    src/actor_injector.cpp
    src/native_actor_runtime.cpp
    src/console_command.cpp
    src/cheat_command.cpp
    src/engine_probe.cpp
    src/vehicle_customization.cpp
    src/road_network.cpp
    src/world_events.cpp
    resources/truckroad_brand.rc
    ${IMGUI_SOURCES}
    ${MINHOOK_SOURCES}
)

add_library(truckroad SHARED ${CLIENT_SOURCES})

target_link_libraries(truckroad PRIVATE
    d3d11
    d3dcompiler
    dxgi
    dwmapi
    ws2_32
    user32
    gdi32
    winmm
    psapi
)

target_link_options(truckroad PRIVATE
    -static
    -static-libgcc
    -static-libstdc++
)

set_target_properties(truckroad PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/build/bin"
    PREFIX ""
)

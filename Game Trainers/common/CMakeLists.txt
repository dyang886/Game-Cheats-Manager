add_library(Common INTERFACE)

# Set include directories for Common
target_include_directories(Common INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Windows libraries the trainer code uses: ws2_32 for CDPBase, psapi and shlwapi for a trainer's own
# calls.
target_link_libraries(Common INTERFACE
    ws2_32
    shlwapi
    psapi
)

# Dear ImGui (MIT, common/imgui, v1.93.1 with the Win32 and DirectX 11 backends) draws the trainer
# window. add_trainer() links it into the executable only, so a payload DLL never carries it.
set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/imgui")
add_library(ImGui STATIC
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_demo.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_win32.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_dx11.cpp"
)
target_include_directories(ImGui PUBLIC "${IMGUI_DIR}" "${IMGUI_DIR}/backends")
# PUBLIC, so the trainer compiles imgui.h exactly as the library did.
target_compile_definitions(ImGui PUBLIC
    IMGUI_DISABLE_DEMO_WINDOWS
    IMGUI_DISABLE_DEBUG_TOOLS
    IMGUI_DISABLE_DEFAULT_FONT
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
)
# What the backends need, and what TrainerApp.h's window calls besides: dwmapi for the dark title bar
# and the refresh rate, windowscodecs (WIC) to decode the cover.
target_link_libraries(ImGui PUBLIC d3d11 d3dcompiler dwmapi imm32 windowscodecs)

# The bridges are loaded into a game to run a trainer's payload there: MonoBridge its Mono.dll (RUNTIME
# mono), GodotBridge its script (RUNTIME godot, 64-bit games only). They go to BRIDGE_DIR, in the build
# tree, where add_trainer() embeds them from.
add_library(MonoBridge SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/include/MonoBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/MonoBridge.def"
)
set(BRIDGES MonoBridge)

if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_library(GodotBridge SHARED "${CMAKE_CURRENT_SOURCE_DIR}/include/GodotBridge.cpp")
    list(APPEND BRIDGES GodotBridge)
endif()

foreach(bridge IN LISTS BRIDGES)
    target_link_libraries(${bridge} PRIVATE Common)
    add_custom_command(TARGET ${bridge} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${bridge}>" "${BRIDGE_DIR}/${bridge}.dll"
        COMMENT "Staging ${bridge}.dll"
        VERBATIM
    )
endforeach()

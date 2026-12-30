add_library(Common INTERFACE)

# Set include directories for Common
target_include_directories(Common INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Per-architecture prebuilt libraries
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(MONO_BRIDGE_DEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libs/x64")
    set(MINHOOK_LIB "${CMAKE_CURRENT_SOURCE_DIR}/libs/x64/libMinHook.x64.lib")
else()
    set(MONO_BRIDGE_DEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libs/x86")
    set(MINHOOK_LIB "${CMAKE_CURRENT_SOURCE_DIR}/libs/x86/libMinHook.x86.lib")
endif()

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

# GodotBridge runs a Godot trainer's script in the game (RUNTIME godot), for 64-bit games only. It goes
# to GODOT_BRIDGE_DLL, in the build tree, where add_trainer() embeds it from.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_library(GodotBridge SHARED "${CMAKE_CURRENT_SOURCE_DIR}/include/GodotBridge.cpp")
    target_link_libraries(GodotBridge PRIVATE Common)
    add_custom_command(TARGET GodotBridge POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:GodotBridge>" "${GODOT_BRIDGE_DLL}"
        COMMENT "Staging GodotBridge.dll"
        VERBATIM
    )
endif()

# Define MonoBridge as a shared library
add_library(MonoBridge SHARED
    "${CMAKE_CURRENT_SOURCE_DIR}/include/MonoBridge.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/include/MonoBridge.def"
)

# Link MonoBridge to Common
target_link_libraries(MonoBridge PRIVATE Common)

# Post-build command to move only MonoBridge.dll to the destination
add_custom_command(TARGET MonoBridge POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:MonoBridge>"
        "${MONO_BRIDGE_DEST_DIR}/MonoBridge.dll"
    COMMENT "Moving MonoBridge.dll to ${MONO_BRIDGE_DEST_DIR}"
)

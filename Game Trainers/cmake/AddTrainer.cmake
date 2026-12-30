# add_trainer() builds one trainer out of the files sitting in its own folder and generates the
# resource script that embeds them. The call is the trainer's manifest: everything about it that is
# not a cheat is declared here, and main.cpp is left holding nothing but the option list.
#
#   add_trainer(
#       ARCH            x64
#       RUNTIME         mono
#       DATE            "2026.12.7"
#       GAME_VERSION    "1.1.1"
#       TRAINER_VERSION "1.0"
#   )
#
# Everything above is required. Nothing defaults, on purpose: a default would let a trainer inherit
# a setting without saying so, and the manifest would stop describing the trainer completely.
#
#   ARCH             x64 or x86; a property of the game, not the trainer
#   RUNTIME          how the trainer reaches the game - see below
#   DATE             the trainer's release date, YYYY.M.D without leading zeros: the "version"
#                    data/gcm_trainers.json lists it with. Bump it here, not in the registry - see
#                    REGISTRY below.
#   GAME_VERSION     version of the game this trainer was built against
#   TRAINER_VERSION  version of the trainer itself
#
# The window has no settings: TrainerApp.h sizes it to the cover and the columns register_cheats()
# fills (ui.column(n)), each column as wide as its widest row in any language.
#
# Optional, and meaningful by their absence:
#
#   TRANSLATION_EXTRA  further files whose text the font subset has to cover, for strings that do
#                      not appear in translations.json
#   IL2CPP_API         RUNTIME il2cpp only: also compile common/include/il2cpp/il2cpp.cpp. Leave off
#                      when the game's IL2CPP runtime is protected and resolved by memory reads.
#   SDK_SOURCES        RUNTIME ue only, and required there: the generated Dumper-7 *_functions.cpp
#                      to compile, which differ per game.
#
# ------------------------------------------------------------------------------------------------
# RUNTIME
#
# It selects the payload built and embedded as RCDATA for the trainer to inject at run time, and
# (for cdp only) what the executable links:
#
#   none     TrainerBase only; no payload, nothing extra linked
#   mono     Mono.cs with common/include/MonoPayload.cs -> Mono.dll, embedded with MonoBridge.dll (a
#            build-order dep, never linked); Mono.dll is checked against the game after every
#            build (see the POST_BUILD steps)
#   il2cpp   IL2CPP.cpp -> IL2CPP.dll against MinHook; adds il2cpp.cpp under IL2CPP_API
#   ue       UE.cpp plus the game's Dumper-7 SDK -> UE.dll against MinHook
#   native   Native.cpp -> Native.dll against MinHook, for a game that is neither of those two
#            (all three include common/include/NativePayload.h)
#   godot    Godot.gd, embedded as text with common/include/GodotPayload.gd and GodotBridge.dll,
#            which runs the two as one script in the game (Godot 4, x64 only)
#   cdp      no payload - drives the game over the DevTools protocol; links winhttp, ole32, comdlg32
#
# The name is derived, not declared: the folder name is already the product name, the executable
# name and the window title's translations.json key, so deriving keeps those in step. A folder
# cannot hold a colon, so "_" in the name stands for ": " and is restored for the title.
#
# ------------------------------------------------------------------------------------------------
# REGISTRY
#
# data/gcm_trainers.json is the list GCM offers trainers from, and keeping it is the maintainer's
# job. The script that does it lives in scripts/maintainer/, which is gitignored: a clone does not
# have it, so its builds skip this step and never touch the file.
#
# Where the script is present, every Release build ends by recording the trainer through
# scripts/maintainer/update_gcm_registry.py: the entry whose gcm_url is
# "GCM/GCM Trainers/<folder>.exe" gets DATE as its version, and a trainer the registry does not
# list yet is added among the GCM trainers at the top, in alphabetical order, under its name less
# " Trainer" - which is why the folder has to end in it. "index" is renumbered 1..n with no gaps.
# Debug builds leave the registry alone. The step runs on every Release build, up to date or not,
# so a DATE bump alone is enough to record.

# GCM's own logo.ico and logo.png, from the app's src/assets one level up: every trainer's icon, and
# the UI demo's icon and cover (demo/CMakeLists.txt).
get_filename_component(GCM_ASSETS_DIR "${CMAKE_SOURCE_DIR}/../src/assets" ABSOLUTE)

# Where common/CMakeLists.txt puts the bridges that mono and godot trainers embed. Both architectures
# are built in the same build tree, so each has a folder of its own.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(BRIDGE_DIR "${CMAKE_BINARY_DIR}/staged/x64")
else()
    set(BRIDGE_DIR "${CMAKE_BINARY_DIR}/staged/x86")
endif()

# The build's own Python, with scripts/requirements.txt in it. Checked here because a missing one would
# otherwise only show as "The system cannot find the path specified" halfway through the build.
set(BUILD_PYTHON "${CMAKE_SOURCE_DIR}/.venv/Scripts/python.exe")
if(NOT EXISTS "${BUILD_PYTHON}")
    message(FATAL_ERROR
        "The build needs a Python environment at .venv. Create it once, in ${CMAKE_SOURCE_DIR}:\n"
        "  python -m venv .venv\n"
        "  .venv\\Scripts\\python -m pip install -r scripts\\requirements.txt")
endif()

# Writes a generated file only when its text is new. build_trainers.ps1 configures before every build,
# and a resources.rc with a new time stamp compiles and links its trainer again, into an executable
# that differs from the last one though nothing in it changed.
function(write_if_changed path text)
    if(EXISTS "${path}")
        file(READ "${path}" current)
        if("${current}" STREQUAL "${text}")
            return()
        endif()
    endif()
    file(WRITE "${path}" "${text}")
endfunction()

function(add_trainer)
    cmake_parse_arguments(ARG
        "IL2CPP_API"
        "ARCH;RUNTIME;DATE;GAME_VERSION;TRAINER_VERSION"
        "SDK_SOURCES;TRANSLATION_EXTRA"
        ${ARGN})

    set(TRAINER_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    get_filename_component(TRAINER_NAME "${TRAINER_DIR}" NAME)
    string(REGEX REPLACE "[^A-Za-z0-9_]" "_" GAME_NAME "${TRAINER_NAME}")

    # A colon is illegal in a Windows path, so a subtitled game is stored with "_" standing in for
    # ": ". The folder and the executable keep the underscore; the window title and its
    # translations.json key use the real name.
    string(REPLACE "_" ": " TRAINER_DISPLAY_NAME "${TRAINER_NAME}")

    # Validate the manifest. A word add_trainer() does not take - a misspelling, or a setting it has
    # dropped - is an error rather than a value swallowed by the argument before it.
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "add_trainer(): unknown arguments for ${TRAINER_NAME}: ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    # DEFINED, not truthiness: CMake reads "0" as false, which would reject a version of "0".
    foreach(required ARCH RUNTIME DATE GAME_VERSION TRAINER_VERSION)
        if(NOT DEFINED ARG_${required} OR ARG_${required} STREQUAL "")
            message(FATAL_ERROR "add_trainer(): ${required} is required for ${TRAINER_NAME}")
        endif()
    endforeach()

    # The registry's own form, so a Release build cannot write a version it would not hold.
    # update_gcm_registry.py also rejects a day the month does not have.
    if(NOT ARG_DATE MATCHES "^[0-9][0-9][0-9][0-9]\\.([1-9]|1[0-2])\\.([1-9]|[12][0-9]|3[01])$")
        message(FATAL_ERROR
            "add_trainer(): DATE '${ARG_DATE}' for ${TRAINER_NAME} is not YYYY.M.D without leading zeros")
    endif()

    # The registry lists the game, not the trainer: "<Game> Trainer" is entered as "<Game>".
    if(NOT TRAINER_DISPLAY_NAME MATCHES "^(.+) Trainer$")
        message(FATAL_ERROR "add_trainer(): ${TRAINER_NAME} must be named \"<Game> Trainer\"")
    endif()
    set(REGISTRY_GAME_NAME "${CMAKE_MATCH_1}")

    if(NOT ARG_ARCH MATCHES "^(x64|x86)$")
        message(FATAL_ERROR "add_trainer(): unsupported ARCH '${ARG_ARCH}' (expected: x64, x86)")
    endif()
    if(NOT ARG_RUNTIME MATCHES "^(none|mono|il2cpp|ue|native|godot|cdp)$")
        message(FATAL_ERROR
            "add_trainer(): unsupported RUNTIME '${ARG_RUNTIME}' (expected: none, mono, il2cpp, ue, native, godot, cdp)")
    endif()
    if(ARG_RUNTIME STREQUAL "godot" AND NOT ARG_ARCH STREQUAL "x64")
        message(FATAL_ERROR "add_trainer(): RUNTIME godot is for x64 games only (GodotBridge.cpp)")
    endif()

    # An option that means nothing for this runtime is an error, not a silent no-op.
    if(ARG_IL2CPP_API AND NOT ARG_RUNTIME STREQUAL "il2cpp")
        message(FATAL_ERROR "add_trainer(): IL2CPP_API only applies to RUNTIME il2cpp")
    endif()
    if(ARG_SDK_SOURCES AND NOT ARG_RUNTIME STREQUAL "ue")
        message(FATAL_ERROR "add_trainer(): SDK_SOURCES only applies to RUNTIME ue")
    endif()
    if(ARG_RUNTIME STREQUAL "ue" AND NOT ARG_SDK_SOURCES)
        message(FATAL_ERROR "add_trainer(): RUNTIME ue needs SDK_SOURCES (the Dumper-7 *_functions.cpp)")
    endif()

    set(TRAINER_DEPS "")
    set(TRAINER_LIBS "")
    # Everything resources.rc names, so that a change to any of it embeds it again.
    set(RC_DEPENDS "${GCM_ASSETS_DIR}/logo.ico" "${TRAINER_DIR}/logo.jpg" "${TRAINER_DIR}/translations.json")
    set(RC_EXTRA "")

    set(MINHOOK_LIB "${CMAKE_SOURCE_DIR}/common/libs/${ARG_ARCH}/libMinHook.${ARG_ARCH}.lib")

    # Build output the trainer embeds but does not keep in source. The generated resources.rc
    # references it by absolute path, so the trainer's folder stays clean.
    set(STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/staged")

    # Font subset, cut down to the glyphs this trainer's text uses.
    set(FONT_OUTPUT "${STAGE_DIR}/NotoSansSC-Subset.ttf")
    set(FONT_INPUTS "${TRAINER_DIR}/translations.json")
    # Absolute, because the script runs in the build tree: DEPENDS resolves a relative path against
    # the trainer's folder, but a COMMAND argument is passed as written.
    foreach(extra IN LISTS ARG_TRANSLATION_EXTRA)
        get_filename_component(extra "${extra}" ABSOLUTE BASE_DIR "${TRAINER_DIR}")
        list(APPEND FONT_INPUTS "${extra}")
    endforeach()
    # ImGui has no font fallback and draws "?" for a glyph the subset lacks, so it also gets ASCII and
    # the language switch's text, whatever the translations hold.
    list(APPEND FONT_INPUTS "${CMAKE_SOURCE_DIR}/common/assets/font_charset.txt")
    add_custom_command(
        OUTPUT "${FONT_OUTPUT}"
        COMMAND "${BUILD_PYTHON}"
                "${CMAKE_SOURCE_DIR}/scripts/font_processor.py"
                ${FONT_INPUTS}
                --font "${CMAKE_SOURCE_DIR}/scripts/NotoSansSC-Regular.ttf"
                --output "${FONT_OUTPUT}"
        DEPENDS "${CMAKE_SOURCE_DIR}/scripts/font_processor.py"
                "${CMAKE_SOURCE_DIR}/scripts/NotoSansSC-Regular.ttf"
                ${FONT_INPUTS}
        COMMENT "Subsetting NotoSansSC-Regular.ttf for ${TRAINER_NAME}"
        VERBATIM
    )
    add_custom_target(${GAME_NAME}_SubsetFont ALL DEPENDS "${FONT_OUTPUT}")
    list(APPEND TRAINER_DEPS ${GAME_NAME}_SubsetFont)
    list(APPEND RC_DEPENDS "${FONT_OUTPUT}")

    # Payload injected into the game.
    if(ARG_RUNTIME STREQUAL "mono")
        foreach(needed Mono.cs Mono.csproj)
            if(NOT EXISTS "${TRAINER_DIR}/${needed}")
                message(FATAL_ERROR "add_trainer(): RUNTIME mono needs ${needed} in ${TRAINER_NAME}")
            endif()
        endforeach()

        set(MONO_DLL "${STAGE_DIR}/Mono.dll")
        set(MONO_TEMP_DIR "${CMAKE_CURRENT_BINARY_DIR}/Mono")

        # The game's own assemblies are inputs too: a game update must recompile the payload, or
        # the build keeps embedding a Mono.dll compiled against the old game, and the check below
        # fails on a payload whose source would compile and resolve fine. They are the HintPaths
        # in Mono.csproj, with MSBuild's %27 turned back into the apostrophe it stands for. Only
        # those that exist are listed - a missing input fails the build, and the game may not be
        # installed here - so editing Mono.csproj reconfigures to pick up the new list.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${TRAINER_DIR}/Mono.csproj")
        file(READ "${TRAINER_DIR}/Mono.csproj" MONO_PROJECT)
        string(REGEX MATCHALL "<HintPath>[^<]*</HintPath>" MONO_HINTS "${MONO_PROJECT}")
        set(MONO_GAME_ASSEMBLIES)
        foreach(hint IN LISTS MONO_HINTS)
            string(REGEX REPLACE "^<HintPath>[ \t\r\n]*|[ \t\r\n]*</HintPath>$" "" hint "${hint}")
            string(REPLACE "%27" "'" hint "${hint}")
            get_filename_component(hint "${hint}" ABSOLUTE BASE_DIR "${TRAINER_DIR}")
            if(EXISTS "${hint}")
                list(APPEND MONO_GAME_ASSEMBLIES "${hint}")
            endif()
        endforeach()

        # BaseOutputPath is deliberately unset: it conflicts with -o and silently produces no
        # assembly. Mono.csproj also disables the SDK's default compile glob, so a stray obj/ left by
        # the IDE cannot be swept in (CS0579 duplicate assembly attributes).
        add_custom_command(
            OUTPUT "${MONO_TEMP_DIR}/bin/Mono.dll"
            COMMAND "dotnet" build "${TRAINER_DIR}/Mono.csproj" -c Release -o "${MONO_TEMP_DIR}/bin"
                    "-p:BaseIntermediateOutputPath=${MONO_TEMP_DIR}/obj/"
                    "-p:MSBuildProjectExtensionsPath=${MONO_TEMP_DIR}/obj/"
            DEPENDS "${TRAINER_DIR}/Mono.cs" "${TRAINER_DIR}/Mono.csproj"
                    "${CMAKE_SOURCE_DIR}/common/include/MonoPayload.cs" ${MONO_GAME_ASSEMBLIES}
            COMMENT "Compiling Mono.cs for ${TRAINER_NAME}"
            VERBATIM
        )
        add_custom_command(
            OUTPUT "${MONO_DLL}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MONO_TEMP_DIR}/bin/Mono.dll" "${MONO_DLL}"
            DEPENDS "${MONO_TEMP_DIR}/bin/Mono.dll"
            COMMENT "Staging Mono.dll for ${TRAINER_NAME}"
        )
        add_custom_target(${GAME_NAME}_Mono ALL DEPENDS "${MONO_DLL}")

        # MonoBridge is built first so its DLL exists to embed; it is not linked.
        list(APPEND TRAINER_DEPS ${GAME_NAME}_Mono MonoBridge)
        list(APPEND RC_DEPENDS "${MONO_DLL}" "${BRIDGE_DIR}/MonoBridge.dll")
        string(APPEND RC_EXTRA
            "MONOBRIDGE_DLL RCDATA \"${BRIDGE_DIR}/MonoBridge.dll\"\n"
            "MONO_DLL RCDATA \"${MONO_DLL}\"\n")

    elseif(ARG_RUNTIME MATCHES "^(il2cpp|ue|native)$")
        # All three build one native DLL against MinHook; only the sources and the name differ.
        if(ARG_RUNTIME STREQUAL "il2cpp")
            set(PAYLOAD_NAME "IL2CPP")
            set(PAYLOAD_SOURCES "${TRAINER_DIR}/IL2CPP.cpp")
            if(ARG_IL2CPP_API)
                list(APPEND PAYLOAD_SOURCES "${CMAKE_SOURCE_DIR}/common/include/il2cpp/il2cpp.cpp")
            endif()
        elseif(ARG_RUNTIME STREQUAL "ue")
            set(PAYLOAD_NAME "UE")
            set(PAYLOAD_SOURCES "${TRAINER_DIR}/UE.cpp" ${ARG_SDK_SOURCES})
        else()
            set(PAYLOAD_NAME "Native")
            set(PAYLOAD_SOURCES "${TRAINER_DIR}/Native.cpp")
        endif()

        if(NOT EXISTS "${TRAINER_DIR}/${PAYLOAD_NAME}.cpp")
            message(FATAL_ERROR
                "add_trainer(): RUNTIME ${ARG_RUNTIME} needs ${PAYLOAD_NAME}.cpp in ${TRAINER_NAME}")
        endif()

        set(PAYLOAD_TARGET "${GAME_NAME}_${PAYLOAD_NAME}")
        set(PAYLOAD_DLL "${STAGE_DIR}/${PAYLOAD_NAME}.dll")

        add_library(${PAYLOAD_TARGET} SHARED ${PAYLOAD_SOURCES})
        target_link_libraries(${PAYLOAD_TARGET} PRIVATE Common "${MINHOOK_LIB}")
        set_target_properties(${PAYLOAD_TARGET} PROPERTIES
            OUTPUT_NAME "${PAYLOAD_NAME}"
            WINDOWS_EXPORT_ALL_SYMBOLS OFF
        )

        if(ARG_RUNTIME STREQUAL "ue")
            set(UE_SDK_DIR "${TRAINER_DIR}/CppSDK")
            if(NOT EXISTS "${UE_SDK_DIR}/SDK/Basic.hpp")
                message(FATAL_ERROR "add_trainer(): Dumper-7 SDK not found at ${UE_SDK_DIR}")
            endif()
            target_include_directories(${PAYLOAD_TARGET} PRIVATE "${UE_SDK_DIR}")
            target_compile_definitions(${PAYLOAD_TARGET} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
            if(MSVC)
                # Dumper-7 SDK translation units are large enough to need /bigobj.
                target_compile_options(${PAYLOAD_TARGET} PRIVATE /bigobj /MP4 /W0)
            endif()
        endif()

        add_custom_command(TARGET ${PAYLOAD_TARGET} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:${PAYLOAD_TARGET}>" "${PAYLOAD_DLL}"
            COMMENT "Staging ${PAYLOAD_NAME}.dll for ${TRAINER_NAME}"
            VERBATIM
        )

        # A Dumper-7 dump is far larger than any trainer compiles, so prune_cpp_sdk.py deletes the
        # files the compiler never opened, reading MSBuild's CL.read.*.tlog logs to know which.
        # Conditional on the generator, not the compiler: MSVC under Ninja writes no tlogs and has no
        # <target>.dir/<Config> layout. The script itself keeps this to Release, since a Debug build
        # reads a different set of files.
        if(ARG_RUNTIME STREQUAL "ue" AND CMAKE_GENERATOR MATCHES "Visual Studio")
            add_custom_command(TARGET ${PAYLOAD_TARGET} POST_BUILD
                COMMAND "${BUILD_PYTHON}"
                    "${CMAKE_SOURCE_DIR}/scripts/prune_cpp_sdk.py"
                    "${UE_SDK_DIR}"
                    "${CMAKE_CURRENT_BINARY_DIR}/${PAYLOAD_TARGET}.dir/$<CONFIG>"
                    --configuration "$<CONFIG>"
                COMMENT "Pruning unused Dumper-7 CppSDK files for ${TRAINER_NAME}"
                VERBATIM
            )
        endif()

        list(APPEND TRAINER_DEPS ${PAYLOAD_TARGET})
        list(APPEND RC_DEPENDS "${PAYLOAD_DLL}")
        string(TOUPPER "${PAYLOAD_NAME}_DLL" PAYLOAD_RESOURCE)
        string(APPEND RC_EXTRA "${PAYLOAD_RESOURCE} RCDATA \"${PAYLOAD_DLL}\"\n")

    elseif(ARG_RUNTIME STREQUAL "godot")
        set(GODOT_SCRIPT "${TRAINER_DIR}/Godot.gd")
        set(GODOT_SHARED_SCRIPT "${CMAKE_SOURCE_DIR}/common/include/GodotPayload.gd")
        if(NOT EXISTS "${GODOT_SCRIPT}")
            message(FATAL_ERROR "add_trainer(): RUNTIME godot needs Godot.gd in ${TRAINER_NAME}")
        endif()

        # The scripts are embedded as they are: the game compiles them. The bridge is built first so
        # its DLL exists to embed; it is not linked.
        list(APPEND TRAINER_DEPS GodotBridge)
        list(APPEND RC_DEPENDS "${GODOT_SCRIPT}" "${GODOT_SHARED_SCRIPT}" "${BRIDGE_DIR}/GodotBridge.dll")
        string(APPEND RC_EXTRA
            "GODOTBRIDGE_DLL RCDATA \"${BRIDGE_DIR}/GodotBridge.dll\"\n"
            "GODOTPAYLOAD_GD RCDATA \"${GODOT_SHARED_SCRIPT}\"\n"
            "GODOT_GD RCDATA \"${GODOT_SCRIPT}\"\n")

    elseif(ARG_RUNTIME STREQUAL "cdp")
        # No payload - the trainer drives the game over a WebSocket. winhttp opens it, comdlg32 is
        # the browse dialog, ole32 the shell calls around it. ws2_32 is already in Common.
        list(APPEND TRAINER_LIBS winhttp ole32 comdlg32)
    endif()

    # Resource script: absolute paths, since it lives in the build tree, not beside what it names.
    set(RC_FILE "${CMAKE_CURRENT_BINARY_DIR}/resources.rc")
    set(RC_CONTENT "APP_ICON ICON \"${GCM_ASSETS_DIR}/logo.ico\"\n")
    string(APPEND RC_CONTENT "LOGO_IMG RCDATA \"${TRAINER_DIR}/logo.jpg\"\n")
    string(APPEND RC_CONTENT "TRANSLATION_JSON RCDATA \"${TRAINER_DIR}/translations.json\"\n")
    string(APPEND RC_CONTENT "FONT_TTF RCDATA \"${FONT_OUTPUT}\"\n")
    string(APPEND RC_CONTENT "${RC_EXTRA}")
    write_if_changed("${RC_FILE}" "${RC_CONTENT}")

    # Executable.
    add_executable(${GAME_NAME} "${TRAINER_DIR}/main.cpp" "${RC_FILE}")
    target_link_libraries(${GAME_NAME} PRIVATE Common ImGui ${TRAINER_LIBS})
    add_dependencies(${GAME_NAME} ${TRAINER_DEPS})
    set_target_properties(${GAME_NAME} PROPERTIES
        WIN32_EXECUTABLE $<$<NOT:$<CONFIG:Debug>>:ON>
        OUTPUT_NAME "${TRAINER_NAME}"
    )

    # What TrainerApp.h builds its TrainerAppInfo from, so main.cpp declares none of it.
    target_compile_definitions(${GAME_NAME} PRIVATE
        TRAINER_APP_NAME="${TRAINER_DISPLAY_NAME}"
        TRAINER_APP_GAME_VERSION="${ARG_GAME_VERSION}"
        TRAINER_APP_TRAINER_VERSION="${ARG_TRAINER_VERSION}"
    )
    # A windowed (non-Debug) build has no WinMain: the CRT's console entry point calls main() there
    # too, and Debug keeps its console for std::cout and std::cerr.
    target_link_options(${GAME_NAME} PRIVATE $<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>)
    set_source_files_properties("${RC_FILE}" PROPERTIES
        LANGUAGE RC
        OBJECT_DEPENDS "${RC_DEPENDS}"
    )

    # The payload check, first of the POST_BUILD steps, so a payload that no longer fits the game
    # stops the trainer short of bin/ and the registry. scripts/verify_payload.ps1 resolves every type
    # and member Mono.dll references against the game's own Managed folder, which Mono.csproj names
    # through its Assembly-CSharp HintPath.
    #
    # The compiler sees full .NET reference assemblies, while the game ships class libraries Unity
    # stripped to what the game itself calls, so a payload that compiles can still call something
    # missing in-game; only this check sees that. MSBuild runs post-build steps on every build, up to
    # date or not. The check is skipped, not failed, when the game is not installed where the project
    # says, or when Mono.Cecil cannot be downloaded on its first run.
    if(ARG_RUNTIME STREQUAL "mono")
        add_custom_command(TARGET ${GAME_NAME} POST_BUILD
            COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
                -File "${CMAKE_SOURCE_DIR}/scripts/verify_payload.ps1"
                -Payload "${MONO_DLL}"
                -Project "${TRAINER_DIR}/Mono.csproj"
                -CacheDir "${CMAKE_BINARY_DIR}/cache"
            COMMENT "Checking ${TRAINER_NAME}'s Mono.dll against the game"
            VERBATIM
        )
    endif()

    add_custom_command(TARGET ${GAME_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${GAME_NAME}>"
            "${CMAKE_BINARY_DIR}/bin/${TRAINER_NAME}/${TRAINER_NAME}.exe"
        COMMAND "mt.exe"
            -manifest "${CMAKE_SOURCE_DIR}/common/assets/elevate.xml"
            "-outputresource:${CMAKE_BINARY_DIR}/bin/${TRAINER_NAME}/${TRAINER_NAME}.exe;1"
        COMMENT "Moving ${TRAINER_NAME}.exe to ${CMAKE_BINARY_DIR}/bin/${TRAINER_NAME} and embedding manifest"
    )

    # Last, so only a build that got this far is recorded. The script keeps it to Release, and a
    # clone, which has no scripts/maintainer/, gets no step at all - see REGISTRY above.
    set(REGISTRY_SCRIPT "${CMAKE_SOURCE_DIR}/scripts/maintainer/update_gcm_registry.py")
    if(EXISTS "${REGISTRY_SCRIPT}")
        add_custom_command(TARGET ${GAME_NAME} POST_BUILD
            COMMAND "${BUILD_PYTHON}"
                "${REGISTRY_SCRIPT}"
                "${CMAKE_SOURCE_DIR}/data/gcm_trainers.json"
                --game-name "${REGISTRY_GAME_NAME}"
                --gcm-url "GCM/GCM Trainers/${TRAINER_NAME}.exe"
                --version "${ARG_DATE}"
                --configuration "$<CONFIG>"
            VERBATIM
        )
    endif()
endfunction()

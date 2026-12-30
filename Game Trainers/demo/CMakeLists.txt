# The UI demo: a window with one of every widget TrainerApp.h draws, backed by a fake Trainer
# (trainer.h) that needs no game. It is for seeing the UI and its states at a glance - after
# changing TrainerApp.h, say - and is not a trainer: it is never copied to bin/, never elevated and
# never recorded in the registry.
#
#   .\build_trainers.ps1 -Demo                       builds it and opens it
#   cmake --build build --target UI_Demo             builds it, into build/demo/<config>/
#
# Its build mirrors add_trainer()'s executable steps (cmake/AddTrainer.cmake) with the parts a
# trainer needs for its game left out. The icon and cover are GCM's own logo (GCM_ASSETS_DIR, set in
# cmake/AddTrainer.cmake).

set(DEMO_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(STAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/staged")

# Font subset, as for a trainer: the demo's text plus ASCII and the language switch.
set(FONT_OUTPUT "${STAGE_DIR}/NotoSansSC-Subset.ttf")
set(FONT_INPUTS
    "${DEMO_DIR}/translations.json"
    "${CMAKE_SOURCE_DIR}/common/assets/font_charset.txt"
)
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
    COMMENT "Subsetting NotoSansSC-Regular.ttf for the UI demo"
    VERBATIM
)
add_custom_target(UI_Demo_SubsetFont DEPENDS "${FONT_OUTPUT}")

set(RC_FILE "${CMAKE_CURRENT_BINARY_DIR}/resources.rc")
string(CONCAT RC_CONTENT
    "APP_ICON ICON \"${GCM_ASSETS_DIR}/logo.ico\"\n"
    "LOGO_IMG RCDATA \"${GCM_ASSETS_DIR}/logo.png\"\n"
    "TRANSLATION_JSON RCDATA \"${DEMO_DIR}/translations.json\"\n"
    "FONT_TTF RCDATA \"${FONT_OUTPUT}\"\n"
)
write_if_changed("${RC_FILE}" "${RC_CONTENT}")
set_source_files_properties("${RC_FILE}" PROPERTIES
    LANGUAGE RC
    OBJECT_DEPENDS "${GCM_ASSETS_DIR}/logo.ico;${GCM_ASSETS_DIR}/logo.png;${DEMO_DIR}/translations.json;${FONT_OUTPUT}"
)

add_executable(UI_Demo "${DEMO_DIR}/main.cpp" "${DEMO_DIR}/trainer.h" "${RC_FILE}")
# comdlg32 for the game path's file picker, as a cdp trainer links it.
target_link_libraries(UI_Demo PRIVATE Common ImGui comdlg32)
add_dependencies(UI_Demo UI_Demo_SubsetFont)
set_target_properties(UI_Demo PROPERTIES
    WIN32_EXECUTABLE $<$<NOT:$<CONFIG:Debug>>:ON>
    OUTPUT_NAME "UI Demo"
)
target_compile_definitions(UI_Demo PRIVATE
    TRAINER_APP_NAME="UI Demo"
    TRAINER_APP_GAME_VERSION="1.0"
    TRAINER_APP_TRAINER_VERSION="1.0"
)
target_link_options(UI_Demo PRIVATE $<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>)

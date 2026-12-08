add_trainer(
    ARCH              x64
    RUNTIME           ue
    DATE              "2026.12.7"
    GAME_VERSION      "2470"
    TRAINER_VERSION   "2.0"
    WINDOW            1300 600
    COLUMN_GAPS       80 20
    COLUMN_ALIGN      top
    ROW_GAP           8
    INFO_ICON
    TRANSLATION_EXTRA translation_extra.txt
    SDK_SOURCES       CppSDK/SDK/Basic.cpp
                      CppSDK/SDK/CoreUObject_functions.cpp
                      CppSDK/SDK/Engine_functions.cpp
                      CppSDK/SDK/CrabChampions_functions.cpp
)

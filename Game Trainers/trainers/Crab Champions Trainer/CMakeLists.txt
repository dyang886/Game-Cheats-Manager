add_trainer(
    ARCH              x64
    RUNTIME           ue
    DATE              "2026.12.8"
    GAME_VERSION      "2470"
    TRAINER_VERSION   "3.0"
    TRANSLATION_EXTRA translation_extra.txt
    SDK_SOURCES       CppSDK/SDK/Basic.cpp
                      CppSDK/SDK/CoreUObject_functions.cpp
                      CppSDK/SDK/Engine_functions.cpp
                      CppSDK/SDK/CrabChampions_functions.cpp
)

add_trainer(
    ARCH            x64
    RUNTIME         ue
    DATE            "2026.12.8"
    GAME_VERSION    "0.6.0"
    TRAINER_VERSION "4.0"
    SDK_SOURCES     CppSDK/SDK/Basic.cpp
                    CppSDK/SDK/CoreUObject_functions.cpp
                    CppSDK/SDK/Engine_functions.cpp
                    CppSDK/SDK/Zeus_functions.cpp
)

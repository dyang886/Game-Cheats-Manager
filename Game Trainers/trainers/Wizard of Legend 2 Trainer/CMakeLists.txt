add_trainer(
    ARCH            x64
    RUNTIME         ue
    DATE            "2026.12.7"
    GAME_VERSION    "0.6.0"
    TRAINER_VERSION "3.0"
    WINDOW          800 600
    COLUMN_GAPS     50
    COLUMN_ALIGN    center
    ROW_GAP         10
    SDK_SOURCES     CppSDK/SDK/Basic.cpp
                    CppSDK/SDK/CoreUObject_functions.cpp
                    CppSDK/SDK/Engine_functions.cpp
                    CppSDK/SDK/Zeus_functions.cpp
)

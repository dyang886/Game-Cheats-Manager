# verify_mono_payload(<target> <payload> <project>)
#
# Checks a mono trainer's payload against the game it runs in, with scripts/verify_payload.ps1: every
# type and member <payload> references has to exist in the game's own Managed folder, which <project>
# (the payload's Mono.csproj) names through its Assembly-CSharp HintPath. A missing one fails the
# build of <target> - the trainer executable - before it is copied to bin/.
#
# It runs as a POST_BUILD step of <target>, so call it before the trainer's other POST_BUILD steps;
# they run in the order they were added. MSBuild runs post-build steps on every build, up to date or
# not, and that is the point: a game update changes what the payload runs against without touching
# anything the build watches, so a payload can be up to date and still out of date.
#
# The check is skipped, not failed, when the game is not installed where the project says (another
# machine, or a game since uninstalled), or when Mono.Cecil cannot be downloaded on its first run.

function(verify_mono_payload TARGET PAYLOAD PROJECT)
    add_custom_command(TARGET ${TARGET} POST_BUILD
        COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/scripts/verify_payload.ps1"
            -Payload "${PAYLOAD}"
            -Project "${PROJECT}"
            -CacheDir "${CMAKE_BINARY_DIR}/cache"
        COMMENT "Checking ${TARGET}'s Mono.dll against the game"
        VERBATIM
    )
endfunction()

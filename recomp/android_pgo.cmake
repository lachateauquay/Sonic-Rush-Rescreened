option(RUSH_ANDROID_PGO_TRAIN "Record compiler profiles in Android QA replays" OFF)
set(RUSH_ANDROID_PGO_PROFILE "" CACHE FILEPATH "Merged Android compiler profile")

if(NOT RUSH_ANDROID_PGO_TRAIN AND NOT RUSH_ANDROID_PGO_PROFILE)
    return()
endif()
if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a" OR NOT NDS_TITLE_BANK_DIR)
    message(FATAL_ERROR "Android PGO requires a static ARM64 game build")
endif()
if(RUSH_ANDROID_PGO_TRAIN AND RUSH_ANDROID_PGO_PROFILE)
    message(FATAL_ERROR "Build with either PGO training or a merged profile")
endif()

set_property(SOURCE "${CMAKE_CURRENT_LIST_DIR}/android_profile.cpp" APPEND PROPERTY
    COMPILE_OPTIONS -fno-profile-generate -fno-profile-use)

if(RUSH_ANDROID_PGO_TRAIN)
    target_compile_options(nds_banks PRIVATE -fprofile-generate)
    target_compile_options(nds_runner PRIVATE -fprofile-generate -fprofile-update=atomic)
    target_compile_definitions(nds_runner PRIVATE RUSH_ANDROID_PGO_TRAIN=1)
    target_link_options(nds_runner PRIVATE -fprofile-generate)
else()
    if(NOT EXISTS "${RUSH_ANDROID_PGO_PROFILE}")
        message(FATAL_ERROR "No merged compiler profile at ${RUSH_ANDROID_PGO_PROFILE}")
    endif()
    target_compile_options(nds_banks PRIVATE
        "-fprofile-use=${RUSH_ANDROID_PGO_PROFILE}" -fsplit-machine-functions -fomit-frame-pointer)
    target_compile_options(nds_runner PRIVATE "-fprofile-use=${RUSH_ANDROID_PGO_PROFILE}"
        -fsplit-machine-functions)
    # The profile contents affect compilation even if the path stays the same.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${RUSH_ANDROID_PGO_PROFILE}")
    file(SHA256 "${RUSH_ANDROID_PGO_PROFILE}" rush_pgo_digest)
    target_compile_definitions(nds_banks PRIVATE "RUSH_ANDROID_PGO_DIGEST=${rush_pgo_digest}")
    target_compile_definitions(nds_runner PRIVATE "RUSH_ANDROID_PGO_DIGEST=${rush_pgo_digest}")
endif()

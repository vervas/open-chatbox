cmake_minimum_required(VERSION 3.16)
project(chatbox C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Build backend option: SDL2 (default, for Docker/dev) or FB (for Raspberry Pi).
# Configured with Emscripten (emcmake, `make web`) it is always WEB: the
# browser build, docs/web.md.
set(CHATBOX_BACKEND "SDL2" CACHE STRING "Display backend: SDL2, FB or WEB (Emscripten)")
if(EMSCRIPTEN)
    set(CHATBOX_BACKEND "WEB" CACHE STRING "" FORCE)
elseif(CHATBOX_BACKEND STREQUAL "WEB")
    message(FATAL_ERROR "CHATBOX_BACKEND=WEB needs Emscripten: use `make web` (docs/web.md)")
endif()

# Profiling: adds main-loop watchdog, section timers, and enables LVGL
# LV_USE_PERF_MONITOR / LV_USE_MEM_MONITOR overlays via lv_conf.h.
option(CHATBOX_PROFILE "Enable on-device profiling instrumentation" OFF)
# A bar along the bottom of every screen showing which keys do what
# (docs/design.md). Off: apps get the full 800 px. On by default in the
# browser build, where the kiosk's keys aren't in anyone's head yet.
if(EMSCRIPTEN)
    option(CHATBOX_KEY_HINTS "Show the key-hint bar" ON)
else()
    option(CHATBOX_KEY_HINTS "Show the key-hint bar" OFF)
endif()
if(CHATBOX_KEY_HINTS)
    add_compile_definitions(CHATBOX_KEY_HINTS)
endif()

message(STATUS "Chatbox backend: ${CHATBOX_BACKEND}")
message(STATUS "Chatbox profiling: ${CHATBOX_PROFILE}")

# -------------------------------------------------------------------------
# LVGL configuration
# -------------------------------------------------------------------------
# LVGL is built from a patched copy in the build directory, never from
# lib/lvgl itself: lib/lvgl stays exactly the submodule's commit, and every
# configure that finds LVGL or the patch changed makes the copy again from
# it, then applies patches/lvgl-keyboard-drivers.patch (custom key codes
# for the SDL and libinput keyboard drivers, docs/development.md). There is
# no state to track: the copy is always pristine + this patch, or the
# configure stops.
#
# The copy is LVGL's src/ and its CMake files (~20 MB), not just the two
# drivers: they include their neighbours by relative path. A stamp (the
# patch's hash and every LVGL source's path and time) says when to copy
# again, and every LVGL source is a configure dependency, so a submodule
# update or an edit there makes `cmake --build` reconfigure.
#
# One exception, for changing the patch: when lib/lvgl's uncommitted
# changes are exactly the patch (git diff == the file), they are built as
# they are. That is also the state the old in-place hook left. Any other
# local change there stops the configure.
set(LVGL_SRC   "${CMAKE_CURRENT_SOURCE_DIR}/lib/lvgl")
set(LVGL_PATCH "${CMAKE_CURRENT_SOURCE_DIR}/patches/lvgl-keyboard-drivers.patch")
set(LVGL_WORK  "${CMAKE_BINARY_DIR}/lvgl-patched")
set(LVGL_STAMP "${LVGL_WORK}/.chatbox-stamp")

# git apply on plain files: GIT_CEILING_DIRECTORIES keeps git from taking
# the build directory's enclosing repository for the copy's (it would then
# skip every file as outside it and report success with nothing applied).
function(lvgl_git_apply out)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env
            "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}"
            git apply ${ARGN}
        WORKING_DIRECTORY "${LVGL_WORK}"
        RESULT_VARIABLE rc OUTPUT_VARIABLE log ERROR_VARIABLE log)
    set(${out} ${rc} PARENT_SCOPE)
    set(${out}_LOG "${log}" PARENT_SCOPE)
endfunction()

file(GLOB_RECURSE LVGL_SOURCES LIST_DIRECTORIES false
    "${LVGL_SRC}/src/*" "${LVGL_SRC}/env_support/cmake/*")
list(APPEND LVGL_SOURCES "${LVGL_SRC}/CMakeLists.txt" "${LVGL_SRC}/lvgl.h"
    "${LVGL_SRC}/lv_version.h" "${LVGL_SRC}/lv_version.h.in" "${LVGL_SRC}/lvgl.pc.in")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${LVGL_PATCH} ${LVGL_SOURCES})

# Uncommitted changes in lib/lvgl (only where git works there; the Pi's
# deployed copy has none, and deploy-to-pi.sh refuses a dirty lib/lvgl).
# Only lib/lvgl's own repository: without a .git there, git would diff
# whatever repository encloses it, hence the check and the ceiling.
set(LVGL_AS_IS FALSE)
set(LVGL_DIFF_RC 1)
if(EXISTS "${LVGL_SRC}/.git")
    execute_process(COMMAND ${CMAKE_COMMAND} -E env
            "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_SOURCE_DIR}/lib"
            git -C "${LVGL_SRC}" -c diff.noprefix=false -c diff.mnemonicPrefix=false
            diff --no-color --no-ext-diff HEAD
        RESULT_VARIABLE LVGL_DIFF_RC OUTPUT_VARIABLE LVGL_DIFF ERROR_QUIET)
endif()
if(LVGL_DIFF_RC EQUAL 0 AND NOT LVGL_DIFF STREQUAL "")
    file(READ "${LVGL_PATCH}" LVGL_PATCH_TEXT)
    if(LVGL_DIFF STREQUAL LVGL_PATCH_TEXT)
        set(LVGL_AS_IS TRUE)
        message(STATUS "LVGL keyboard patch: lib/lvgl's local changes are exactly the patch; building them as they are")
    else()
        message(FATAL_ERROR
            "LVGL keyboard patch: lib/lvgl has local changes that aren't the patch. "
            "Changing the patch? Regenerate it: "
            "`git -C pi/lib/lvgl diff > pi/patches/lvgl-keyboard-drivers.patch`. "
            "Otherwise drop them: `git -C pi/lib/lvgl checkout -- .`")
    endif()
endif()

file(SHA256 "${LVGL_PATCH}" LVGL_STAMP_TEXT)
string(APPEND LVGL_STAMP_TEXT " as-is=${LVGL_AS_IS}\n")
foreach(f IN LISTS LVGL_SOURCES)
    file(TIMESTAMP "${f}" t "%s" UTC)
    string(APPEND LVGL_STAMP_TEXT "${f} ${t}\n")
endforeach()
string(SHA256 LVGL_STAMP_TEXT "${LVGL_STAMP_TEXT}")
set(LVGL_STAMP_OLD "")
if(EXISTS "${LVGL_STAMP}")
    file(READ "${LVGL_STAMP}" LVGL_STAMP_OLD)
endif()

if(LVGL_STAMP_OLD STREQUAL LVGL_STAMP_TEXT)
    message(STATUS "LVGL keyboard patch: patched copy up to date")
else()
    file(REMOVE_RECURSE "${LVGL_WORK}")
    file(MAKE_DIRECTORY "${LVGL_WORK}/env_support")
    file(COPY "${LVGL_SRC}/src" DESTINATION "${LVGL_WORK}")
    file(COPY "${LVGL_SRC}/env_support/cmake" DESTINATION "${LVGL_WORK}/env_support")
    file(COPY "${LVGL_SRC}/CMakeLists.txt" "${LVGL_SRC}/lvgl.h" "${LVGL_SRC}/lv_version.h"
        "${LVGL_SRC}/lv_version.h.in" "${LVGL_SRC}/lvgl.pc.in" DESTINATION "${LVGL_WORK}")
    # file(COPY) keeps the sources' times. A file an earlier patch changed
    # and this one doesn't would come back with its old checkout time,
    # older than the object built from the patched version, and never be
    # recompiled. Everything copied is new: LVGL rebuilds whole (only when
    # the patch or LVGL changed).
    file(GLOB_RECURSE LVGL_COPIED LIST_DIRECTORIES false "${LVGL_WORK}/*")
    file(TOUCH_NOCREATE ${LVGL_COPIED})
    if(NOT LVGL_AS_IS)
        lvgl_git_apply(LVGL_APPLY "${LVGL_PATCH}")
        if(NOT LVGL_APPLY EQUAL 0)
            lvgl_git_apply(LVGL_APPLIED --check --reverse "${LVGL_PATCH}")
            file(REMOVE_RECURSE "${LVGL_WORK}")
            if(LVGL_APPLIED EQUAL 0)
                message(FATAL_ERROR
                    "LVGL keyboard patch: lib/lvgl already has it applied in place "
                    "(the old configure hook did that). Reset it: "
                    "`git -C pi/lib/lvgl checkout -- .` (on the Pi: deploy again "
                    "from a clean tree).")
            endif()
            message(FATAL_ERROR
                "LVGL keyboard patch: it doesn't apply to lib/lvgl (${LVGL_APPLY_LOG}). "
                "If lib/lvgl moved to another LVGL version, the patch needs "
                "regenerating against it (docs/development.md); if lib/lvgl has "
                "local changes, reset it: `git -C pi/lib/lvgl checkout -- .`")
        endif()
    endif()
    file(WRITE "${LVGL_STAMP}" "${LVGL_STAMP_TEXT}")
    message(STATUS "LVGL keyboard patch: made the patched copy in ${LVGL_WORK}")
endif()

# Place lv_conf.h in pi/conf/ — tell LVGL via LV_CONF_PATH
set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/conf/lv_conf.h" CACHE STRING "")
set(LV_CONF_INCLUDE_SIMPLE OFF CACHE BOOL "")
set(LV_LVGL_H_INCLUDE_SIMPLE ON CACHE BOOL "")
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "")
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "")
if(EMSCRIPTEN)
    set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "")
endif()

add_subdirectory("${LVGL_WORK}" lib/lvgl)
add_subdirectory(lib/cJSON)

# -------------------------------------------------------------------------
# Backend-specific definitions and libraries
# -------------------------------------------------------------------------
set(CHATBOX_BACKEND_DEFS "")
set(CHATBOX_BACKEND_LIBS "")

if(CHATBOX_BACKEND STREQUAL "SDL2")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED sdl2)
    list(APPEND CHATBOX_BACKEND_DEFS CHATBOX_USE_SDL)
    list(APPEND CHATBOX_BACKEND_LIBS ${SDL2_LIBRARIES})
    include_directories(${SDL2_INCLUDE_DIRS})
    link_directories(${SDL2_LIBRARY_DIRS})
    # Pass the backend define to LVGL so lv_conf.h enables LV_USE_SDL
    target_compile_definitions(lvgl PUBLIC CHATBOX_USE_SDL)
    target_include_directories(lvgl PUBLIC ${SDL2_INCLUDE_DIRS})
elseif(CHATBOX_BACKEND STREQUAL "FB")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBINPUT REQUIRED libinput)
    pkg_check_modules(LIBEVDEV REQUIRED libevdev)
    pkg_check_modules(XKBCOMMON REQUIRED xkbcommon)
    list(APPEND CHATBOX_BACKEND_DEFS CHATBOX_USE_FB)
    list(APPEND CHATBOX_BACKEND_LIBS
        ${LIBINPUT_LIBRARIES}
        ${LIBEVDEV_LIBRARIES}
        ${XKBCOMMON_LIBRARIES}
    )
    include_directories(
        ${LIBINPUT_INCLUDE_DIRS}
        ${LIBEVDEV_INCLUDE_DIRS}
        ${XKBCOMMON_INCLUDE_DIRS}
    )
    # Pass the backend define to LVGL so lv_conf.h enables LV_USE_LINUX_FBDEV
    target_compile_definitions(lvgl PUBLIC CHATBOX_USE_FB)
elseif(CHATBOX_BACKEND STREQUAL "WEB")
    # The SDL backend on Emscripten's SDL2 port, plus the browser switches
    # (main.c's header): the browser's main loop and keyboard, Matrix over
    # fetch instead of curl, no mpv.
    list(APPEND CHATBOX_BACKEND_DEFS
        CHATBOX_USE_SDL CHATBOX_WEB CHATBOX_HTTP_FETCH CHATBOX_NO_MPV_PLAYER)
    target_compile_definitions(lvgl PUBLIC CHATBOX_USE_SDL)
    target_compile_options(lvgl PUBLIC -sUSE_SDL=2)
else()
    message(FATAL_ERROR "Unknown CHATBOX_BACKEND: ${CHATBOX_BACKEND}. Use SDL2, FB or WEB.")
endif()

# -------------------------------------------------------------------------
# The Matrix dispatcher's transport (matrix_http.h): libcurl, or the
# browser's fetch in the web build.
# -------------------------------------------------------------------------
if(CHATBOX_BACKEND STREQUAL "WEB")
    set(MATRIX_HTTP_SOURCE src/matrix_http_fetch.c)
    set(CURL_LIBRARIES "")
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(CURL REQUIRED libcurl)
    include_directories(${CURL_INCLUDE_DIRS})
    set(MATRIX_HTTP_SOURCE src/matrix_http_curl.c)
endif()

# -------------------------------------------------------------------------
# Include paths
# -------------------------------------------------------------------------
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/conf
    ${LVGL_WORK}
    ${CMAKE_CURRENT_SOURCE_DIR}/lib/cJSON
)

# -------------------------------------------------------------------------
# SQLite (music library reader + indexer). Optional: without it the kiosk
# still builds, with library_stub.c (music shows "No music yet"), and the
# indexer and its tests are skipped.
# -------------------------------------------------------------------------
if(CHATBOX_BACKEND STREQUAL "WEB")
    # The browser build has no music files to index and no player: the
    # stub library ("No music yet").
    set(SQLITE3_FOUND FALSE)
else()
    pkg_check_modules(SQLITE3 sqlite3)
endif()
if(NOT SQLITE3_FOUND AND NOT CHATBOX_BACKEND STREQUAL "WEB")
    find_package(SQLite3 QUIET)
    if(SQLite3_FOUND)
        set(SQLITE3_FOUND TRUE)
        set(SQLITE3_INCLUDE_DIRS ${SQLite3_INCLUDE_DIRS})
        set(SQLITE3_LIBRARIES ${SQLite3_LIBRARIES})
        set(SQLITE3_LIBRARY_DIRS "")
    endif()
endif()

if(SQLITE3_FOUND)
    set(MUSIC_LIBRARY_SOURCES src/library.c)
elseif(CHATBOX_BACKEND STREQUAL "WEB")
    set(MUSIC_LIBRARY_SOURCES src/library_stub.c)
else()
    set(MUSIC_LIBRARY_SOURCES src/library_stub.c)
    message(WARNING "sqlite3 not found: chatbox is built with a stub music library "
                    "(music always shows \"No music yet\"); chatbox-indexer, "
                    "test_indexer and test_library are not built (install libsqlite3-dev)")
endif()

# -------------------------------------------------------------------------
# libjpeg / libpng (photos, docs/photos.md). Optional: without one, that
# format never decodes (the UI shows its placeholder); photos are still
# saved from chat.
# -------------------------------------------------------------------------
if(CHATBOX_BACKEND STREQUAL "WEB")
    # Emscripten's ports (-sUSE_LIBJPEG / -sUSE_LIBPNG, on the chatbox
    # target below).
    set(JPEG_FOUND TRUE)
    set(PNG_FOUND TRUE)
else()
    pkg_check_modules(JPEG libjpeg)
    pkg_check_modules(PNG libpng)
endif()
set(PHOTO_DECODE_DEFS "")
set(PHOTO_DECODE_INCS "")
set(PHOTO_DECODE_LIBDIRS "")
set(PHOTO_DECODE_LIBS "")
if(JPEG_FOUND)
    list(APPEND PHOTO_DECODE_DEFS CHATBOX_HAVE_LIBJPEG)
    list(APPEND PHOTO_DECODE_INCS ${JPEG_INCLUDE_DIRS})
    list(APPEND PHOTO_DECODE_LIBDIRS ${JPEG_LIBRARY_DIRS})
    list(APPEND PHOTO_DECODE_LIBS ${JPEG_LIBRARIES})
else()
    message(WARNING "libjpeg not found: JPEG photos will not show (install libjpeg-dev)")
endif()
if(PNG_FOUND)
    list(APPEND PHOTO_DECODE_DEFS CHATBOX_HAVE_LIBPNG)
    list(APPEND PHOTO_DECODE_INCS ${PNG_INCLUDE_DIRS})
    list(APPEND PHOTO_DECODE_LIBDIRS ${PNG_LIBRARY_DIRS})
    list(APPEND PHOTO_DECODE_LIBS ${PNG_LIBRARIES})
else()
    message(WARNING "libpng not found: PNG photos will not show (install libpng-dev)")
endif()

# A target that decodes photos (photo_decode.c).
function(chatbox_use_photo_decode tgt)
    target_compile_definitions(${tgt} PRIVATE ${PHOTO_DECODE_DEFS})
    target_include_directories(${tgt} PRIVATE ${PHOTO_DECODE_INCS})
    target_link_directories(${tgt} PRIVATE ${PHOTO_DECODE_LIBDIRS})
    target_link_libraries(${tgt} ${PHOTO_DECODE_LIBS})
endfunction()

# Photos: the library, the decoder, the chat inbox and the UI. Shared by
# chatbox and test_keyboard.
set(PHOTO_SOURCES
    src/photo_lib.c
    src/photo_decode.c
    src/photo_inbox.c
    src/ui_photo_img.c
    src/ui_photos.c
    src/app_photos.c
)

# Music UI + player, shared by chatbox and test_keyboard. The web build has
# no mpv (CHATBOX_NO_MPV_PLAYER).
set(MUSIC_SOURCES
    src/ui_music.c
    src/text_nfc.c
    ${MUSIC_LIBRARY_SOURCES}
)
if(NOT CHATBOX_BACKEND STREQUAL "WEB")
    list(APPEND MUSIC_SOURCES src/player.c)
endif()

# The shared look (ui_theme.h) and its fonts, for chatbox and test_keyboard.
set(THEME_SOURCES
    src/ui_theme.c
    src/ui_hints.c
    src/ui_xmas.c
    src/font_chat_28.c
    src/font_chat_36.c
    src/font_chat_48.c
    src/font_title_28.c
    src/font_title_36.c
    src/font_title_48.c
    src/font_icon_120.c
    src/font_count_96.c
)

# -------------------------------------------------------------------------
# chatbox main binary
# -------------------------------------------------------------------------
add_executable(chatbox
    src/main.c
    src/shell.c
    src/switcher.c
    src/app_chat.c
    src/app_music.c
    ${MUSIC_SOURCES}
    ${PHOTO_SOURCES}
    src/key_filter.c
    src/config.c
    src/lang.c
    src/matrix_api.c
    ${MATRIX_HTTP_SOURCE}
    src/msg_cache.c
    src/sync_merge.c
    src/ui_sidebar.c
    src/ui_chat.c
    src/display_sleep.c
    src/avatars.c
    src/emoji_font.c
    src/emoji_lookup.c
    ${THEME_SOURCES}
)

target_compile_definitions(chatbox PRIVATE
    ${CHATBOX_BACKEND_DEFS}
)

if(CHATBOX_PROFILE)
    target_compile_definitions(chatbox PRIVATE CHATBOX_PROFILE)
    # lv_conf.h gates LV_USE_PERF_MONITOR / LV_USE_MEM_MONITOR / LV_LOG_LEVEL
    # on CHATBOX_PROFILE, so LVGL itself must see the define.
    target_compile_definitions(lvgl PUBLIC CHATBOX_PROFILE)
endif()

target_compile_options(chatbox PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(chatbox
    lvgl
    cjson
    ${CURL_LIBRARIES}
    ${CHATBOX_BACKEND_LIBS}
    m
    pthread
)
chatbox_use_photo_decode(chatbox)
if(SQLITE3_FOUND)
    target_include_directories(chatbox PRIVATE ${SQLITE3_INCLUDE_DIRS})
    target_link_directories(chatbox PRIVATE ${SQLITE3_LIBRARY_DIRS})
    target_link_libraries(chatbox ${SQLITE3_LIBRARIES})
endif()

# -------------------------------------------------------------------------
# The browser build (docs/web.md): chatbox becomes index.html + .js +
# .wasm + .data, a static folder. pi/web/build.sh stages what index.data
# packs (the emoji, the default face) into CHATBOX_WEB_STAGE; the page
# (pi/web/shell.html) fetches chatbox.conf and the faces from next to
# index.html before main(). No tests: they run on the native builds.
# -------------------------------------------------------------------------
if(CHATBOX_BACKEND STREQUAL "WEB")
    set(CHATBOX_WEB_STAGE "${CMAKE_BINARY_DIR}/stage" CACHE PATH
        "Files packed into index.data (mounted at / in the browser)")
    set(CHATBOX_WEB_SHELL "${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html" CACHE FILEPATH
        "The page around the canvas")
    target_sources(chatbox PRIVATE src/web_keys.c)
    set_target_properties(chatbox PROPERTIES
        OUTPUT_NAME index
        SUFFIX .html
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/out
    )
    target_compile_options(chatbox PRIVATE -sUSE_LIBJPEG=1 -sUSE_LIBPNG=1)
    # Memory: LVGL's own heap is 16 MB (LV_MEM_SIZE, malloc'd once) with the
    # image cache inside it; SDL's frame buffers, photos and the browser's
    # file system (MEMFS) come on top. 64 MB to start, growable.
    # FS + run dependencies: the page writes chatbox.conf and the faces
    # before main().
    target_link_options(chatbox PRIVATE
        -sUSE_SDL=2
        -sUSE_LIBJPEG=1
        -sUSE_LIBPNG=1
        -sFETCH=1
        -sINITIAL_MEMORY=64MB
        -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=1MB
        -sENVIRONMENT=web
        -sFORCE_FILESYSTEM=1
        -sEXPORTED_RUNTIME_METHODS=FS,addRunDependency,removeRunDependency,ccall
        --shell-file ${CHATBOX_WEB_SHELL}
        --preload-file ${CHATBOX_WEB_STAGE}@/
    )
    set_property(TARGET chatbox APPEND PROPERTY LINK_DEPENDS ${CHATBOX_WEB_SHELL})
    return()
endif()

# -------------------------------------------------------------------------
# test_config binary
# -------------------------------------------------------------------------
add_executable(test_config
    src/test_config.c
    src/config.c
    src/lang.c
)

target_compile_options(test_config PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

# -------------------------------------------------------------------------
# test_api binary
# -------------------------------------------------------------------------
add_executable(test_api
    src/test_api.c
    src/matrix_api.c
    src/matrix_http_curl.c
)

target_compile_options(test_api PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(test_api
    cjson
    ${CURL_LIBRARIES}
    m
)

# -------------------------------------------------------------------------
# test_async binary — exercises the curl_multi-driven dispatcher
# -------------------------------------------------------------------------
add_executable(test_async
    src/test_async.c
    src/matrix_api.c
    src/matrix_http_curl.c
)

target_compile_options(test_async PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(test_async
    cjson
    ${CURL_LIBRARIES}
    m
)

# -------------------------------------------------------------------------
# test_msg_cache binary
# -------------------------------------------------------------------------
add_executable(test_msg_cache
    src/test_msg_cache.c
    src/msg_cache.c
)

target_compile_definitions(test_msg_cache PRIVATE CHATBOX_TESTING)

target_compile_options(test_msg_cache PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(test_msg_cache
    cjson
    m
)

# -------------------------------------------------------------------------
# test_sync_merge binary — /sync into the rooms' timelines (pure C)
# -------------------------------------------------------------------------
add_executable(test_sync_merge
    src/test_sync_merge.c
    src/sync_merge.c
    src/msg_cache.c
)
target_compile_definitions(test_sync_merge PRIVATE CHATBOX_TESTING)
target_compile_options(test_sync_merge PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(test_sync_merge cjson m)

# -------------------------------------------------------------------------
# test_photos — photo library, decoder, chat inbox (pure C + cJSON + curl
# for matrix_mxc_parse; no LVGL). It writes its test JPEGs / PNGs with the
# same libraries.
# -------------------------------------------------------------------------
add_executable(test_photos
    src/test_photos.c
    src/test_photo_fixture.c
    src/photo_lib.c
    src/photo_decode.c
    src/photo_inbox.c
    src/matrix_api.c
    src/matrix_http_curl.c
)
target_compile_definitions(test_photos PRIVATE CHATBOX_TESTING)
target_compile_options(test_photos PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(test_photos cjson ${CURL_LIBRARIES} m)
chatbox_use_photo_decode(test_photos)

# -------------------------------------------------------------------------
# test_key_filter binary — one-shot key filter (pure C, no LVGL)
# -------------------------------------------------------------------------
add_executable(test_key_filter
    src/test_key_filter.c
    src/key_filter.c
)

target_compile_options(test_key_filter PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

# -------------------------------------------------------------------------
# test_lang binary — per-contact language + accent combo (pure C, no LVGL)
# -------------------------------------------------------------------------
add_executable(test_lang
    src/test_lang.c
    src/lang.c
)

target_compile_options(test_lang PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

# -------------------------------------------------------------------------
# test_emoji — which code points draw as a Twemoji PNG (pure C, no LVGL)
# -------------------------------------------------------------------------
add_executable(test_emoji
    src/test_emoji.c
    src/emoji_lookup.c
)

target_compile_definitions(test_emoji PRIVATE
    EMOJI_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src/assets/emoji"
)

target_compile_options(test_emoji PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

# -------------------------------------------------------------------------
# test_player — the player core / mpv client (src/player.c, docs/player-spec.md
# §9) against an in-process fake mpv, plus test_fake_mpv, a stand-in mpv
# binary for the one test that spawns a real process. Pure C + cJSON: no
# LVGL, no SQLite (the queue takes ids and paths).
# -------------------------------------------------------------------------
add_executable(test_player
    src/test_player.c
    src/player.c
)
target_compile_definitions(test_player PRIVATE CHATBOX_TESTING)

add_executable(test_fake_mpv
    src/test_fake_mpv.c
)
add_dependencies(test_player test_fake_mpv)

foreach(tgt test_player test_fake_mpv)
    target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(${tgt} cjson)
endforeach()
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(test_player PRIVATE -Wno-format-truncation)
endif()

# -------------------------------------------------------------------------
# chatbox-indexer daemon + test_indexer (music library, docs/player-spec.md
# §2–§3), and test_library for the UI's read-only library reader
# (src/library.c, §7.7). C11, SQLite, cJSON; no LVGL. Without SQLite dev
# files these targets are skipped (see the warning above).
# -------------------------------------------------------------------------
if(SQLITE3_FOUND)
    set(INDEXER_SOURCES
        src/indexer_scan.c
        src/indexer_probe.c
        src/indexer_watch.c
    )

    add_executable(chatbox-indexer
        src/indexer_main.c
        src/config.c
        src/lang.c
        ${INDEXER_SOURCES}
    )

    add_executable(test_indexer
        src/test_indexer.c
        src/test_music_fixture.c
        ${INDEXER_SOURCES}
    )

    # The DB is built by the real indexer scan with test_indexer's stubs.
    add_executable(test_library
        src/test_library.c
        src/test_music_fixture.c
        src/library.c
        src/text_nfc.c
        ${INDEXER_SOURCES}
    )
    target_compile_definitions(test_library PRIVATE CHATBOX_TESTING)

    foreach(tgt chatbox-indexer test_indexer test_library)
        target_compile_options(${tgt} PRIVATE -Wall -Wextra -Wno-unused-parameter)
        target_include_directories(${tgt} PRIVATE ${SQLITE3_INCLUDE_DIRS})
        target_link_directories(${tgt} PRIVATE ${SQLITE3_LIBRARY_DIRS})
        target_link_libraries(${tgt} cjson ${SQLITE3_LIBRARIES})
    endforeach()
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        # Fixture paths are snprintf'd into PATH_MAX buffers on purpose.
        target_compile_options(test_indexer PRIVATE -Wno-format-truncation)
        target_compile_options(test_library PRIVATE -Wno-format-truncation)
    endif()
endif()

# -------------------------------------------------------------------------
# test_keyboard binary (headless keyboard navigation tests)
# -------------------------------------------------------------------------
add_executable(test_keyboard
    src/test_keyboard.c
    src/shell.c
    src/switcher.c
    src/app_chat.c
    src/app_music.c
    ${MUSIC_SOURCES}
    ${PHOTO_SOURCES}
    src/key_filter.c
    src/config.c
    src/lang.c
    src/msg_cache.c
    src/matrix_api.c
    src/matrix_http_curl.c
    src/ui_sidebar.c
    src/ui_chat.c
    src/display_sleep.c
    src/avatars.c
    src/emoji_font.c
    src/emoji_lookup.c
    ${THEME_SOURCES}
)

target_compile_definitions(test_keyboard PRIVATE CHATBOX_TESTING)
chatbox_use_photo_decode(test_keyboard)

target_compile_options(test_keyboard PRIVATE
    -Wall -Wextra -Wno-unused-parameter
)

target_link_libraries(test_keyboard
    lvgl
    cjson
    ${CURL_LIBRARIES}
    ${CHATBOX_BACKEND_LIBS}
    m
    pthread
)
# The music groups build a real library DB with the indexer's scan and the
# stub prober (test_music_fixture.c); without SQLite they are skipped.
if(SQLITE3_FOUND)
    target_sources(test_keyboard PRIVATE src/test_music_fixture.c src/test_photo_fixture.c ${INDEXER_SOURCES})
    target_compile_definitions(test_keyboard PRIVATE CHATBOX_HAVE_SQLITE)
    target_include_directories(test_keyboard PRIVATE ${SQLITE3_INCLUDE_DIRS})
    target_link_directories(test_keyboard PRIVATE ${SQLITE3_LIBRARY_DIRS})
    target_link_libraries(test_keyboard ${SQLITE3_LIBRARIES})
    if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
        target_compile_options(test_keyboard PRIVATE -Wno-format-truncation)
    endif()
endif()

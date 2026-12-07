cmake_minimum_required(VERSION 3.14)
project(ClipVault LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)

# CUI sits in vendor/ as a plain subdirectory. It is not committed, so clone it
# there first (see the README); after that the build downloads nothing.
set(CUI_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CUI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(vendor/CUI EXCLUDE_FROM_ALL)

add_executable(clipvault
    src/main.c
    src/app.c
    src/clip_store.c
    src/i18n.c
    src/text_view.c
    src/clip_capture_win32.c)
target_include_directories(clipvault PRIVATE src)
target_link_libraries(clipvault PRIVATE cui::cui)
if(WIN32)
    target_link_libraries(clipvault PRIVATE shell32 shlwapi)
endif()
if(MSVC)
    # the sources are UTF-8: the UI uses · and ×, and the sample clips are Chinese
    target_compile_options(clipvault PRIVATE /utf-8)
    # the icon: one resource, id 1, which CUI's Win32 backend loads as the
    # window class icon (see src/clipvault.rc and tools/make_icon.py)
    enable_language(RC)
    target_sources(clipvault PRIVATE src/clipvault.rc)
endif()
cui_app_target(clipvault)
set_target_properties(clipvault PROPERTIES OUTPUT_NAME "ClipVault")

# The store has no UI in it, so it is tested on its own: no window, no clipboard.
enable_testing()
add_executable(store_test tests/test_store.c src/clip_store.c src/i18n.c src/text_view.c)
target_include_directories(store_test PRIVATE src)
if(MSVC)
    target_compile_options(store_test PRIVATE /utf-8)
endif()
add_test(NAME store COMMAND store_test)

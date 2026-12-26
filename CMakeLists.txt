cmake_minimum_required(VERSION 3.20)
project(dice_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DICE_BUILD_CLI "Build the headless dice_cli" ON)
option(DICE_BUILD_TESTS "Build tests" ON)
option(DICE_BUILD_GUI "Build the dice_game GUI (hello_imgui + OpenGL)" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set(DICE_WARNINGS -Wall -Wextra -Wpedantic)
endif()

if(EMSCRIPTEN)
  # Emscripten disables C++ exception catching by default; the rules engine
  # reports invalid transitions with exceptions.
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
endif()

# --- core: rules, RNG, values, bots (no dependencies) -------------------------
add_library(dice_core STATIC
  src/core/bot.cpp
  src/core/die.cpp
  src/core/distribution.cpp
  src/core/match.cpp
  src/core/rng.cpp
  src/core/value.cpp
)
target_include_directories(dice_core PUBLIC include)
target_compile_options(dice_core PRIVATE ${DICE_WARNINGS})

# --- headless CLI -------------------------------------------------------------
if(DICE_BUILD_CLI)
  add_executable(dice_cli src/cli/main.cpp src/cli/stats.cpp)
  target_link_libraries(dice_cli PRIVATE dice_core)
  target_compile_options(dice_cli PRIVATE ${DICE_WARNINGS})
  if(EMSCRIPTEN)
    # Runnable as `node dice_cli.js ...`.
    target_link_options(dice_cli PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
  endif()
endif()

# --- GUI ----------------------------------------------------------------------
if(DICE_BUILD_GUI)
  # All third-party code comes from the submodules: never let hello_imgui
  # download anything at configure time.
  set(HELLOIMGUI_USE_GLFW3 ON CACHE BOOL "")
  set(HELLOIMGUI_HAS_OPENGL3 ON CACHE BOOL "")
  set(HELLOIMGUI_USE_FREETYPE OFF CACHE BOOL "")
  set(HELLOIMGUI_DOWNLOAD_GLFW_IF_NEEDED OFF CACHE BOOL "")
  set(HELLOIMGUI_DOWNLOAD_SDL_IF_NEEDED OFF CACHE BOOL "")
  set(HELLOIMGUI_DOWNLOAD_FREETYPE_IF_NEEDED OFF CACHE BOOL "")
  set(HELLOIMGUI_BUILD_DEMOS OFF CACHE BOOL "")
  set(HELLOIMGUI_INSTALL OFF CACHE BOOL "")
  set(HELLOIMGUI_ADD_APP_WITH_INSTALL OFF CACHE BOOL "")

  if(NOT EMSCRIPTEN)
    # Under emscripten hello_imgui uses the contrib.glfw3 port instead.
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "")
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "")
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "")
    set(GLFW_INSTALL OFF CACHE BOOL "")
    add_subdirectory(third_party/glfw EXCLUDE_FROM_ALL)
  endif()

  set(GLM_BUILD_LIBRARY OFF CACHE BOOL "")
  set(GLM_BUILD_INSTALL OFF CACHE BOOL "")
  add_subdirectory(third_party/glm EXCLUDE_FROM_ALL)

  add_subdirectory(third_party/hello_imgui EXCLUDE_FROM_ALL)

  hello_imgui_add_app(dice_game src/app/main.cpp)
  target_link_libraries(dice_game PRIVATE dice_core glm::glm-header-only)
  target_compile_options(dice_game PRIVATE ${DICE_WARNINGS})

  if(EMSCRIPTEN)
    # hello_imgui unconditionally links apps with -sUSE_SDL=2 -sASSERTIONS. We
    # use the glfw backend, so SDL is dead weight; keep assertions for Debug only.
    get_target_property(_dice_link_opts dice_game LINK_OPTIONS)
    list(REMOVE_ITEM _dice_link_opts -sUSE_SDL=2 -sASSERTIONS)
    set_target_properties(dice_game PROPERTIES LINK_OPTIONS "${_dice_link_opts}")
    target_link_options(dice_game PRIVATE $<$<CONFIG:Debug>:-sASSERTIONS>)
  endif()
endif()

# --- tests --------------------------------------------------------------------
if(DICE_BUILD_TESTS)
  enable_testing()
  add_executable(core_tests tests/core_tests.cpp)
  target_link_libraries(core_tests PRIVATE dice_core)
  target_compile_options(core_tests PRIVATE ${DICE_WARNINGS})
  if(EMSCRIPTEN)
    target_link_options(core_tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
    add_test(NAME core_tests COMMAND node $<TARGET_FILE:core_tests>)
  else()
    add_test(NAME core_tests COMMAND core_tests)
  endif()
endif()

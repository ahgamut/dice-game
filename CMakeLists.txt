cmake_minimum_required(VERSION 3.20)
project(dice_game LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(DICE_BUILD_CLI "Build the headless dice_cli" ON)
option(DICE_BUILD_TESTS "Build tests" ON)
option(DICE_BUILD_GUI "Build the dice_game GUI (hello_imgui + OpenGL)" ON)
option(DICE_BUILD_SIM "Build the Jolt-based roll simulator" ON)
# The GL-free graphics code (glm) and its tests. Off by default without the
# GUI, so the headless CLI builds don't pull in glm.
option(DICE_BUILD_GFX "Build the GL-free graphics library and its tests (glm)" ${DICE_BUILD_GUI})
if(DICE_BUILD_GUI AND NOT DICE_BUILD_SIM)
  message(FATAL_ERROR "DICE_BUILD_GUI requires DICE_BUILD_SIM")
endif()
if(DICE_BUILD_GUI AND NOT DICE_BUILD_GFX)
  message(FATAL_ERROR "DICE_BUILD_GUI requires DICE_BUILD_GFX")
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set(DICE_WARNINGS -Wall -Wextra -Wpedantic)
endif()

if(EMSCRIPTEN)
  # Emscripten disables C++ exception catching by default; the rules engine
  # reports invalid transitions with exceptions. Use the JavaScript-based
  # support: -fwasm-exceptions is smaller, but its instruction set has
  # changed between browser versions (a page built with the legacy 'try'
  # instruction failed to render in a current browser).
  add_compile_options(-fexceptions)
  add_link_options(-fexceptions)
endif()

# --- core: rules, RNG, values, bots (no dependencies) -------------------------
add_library(dice_core STATIC
  src/core/bot.cpp
  src/core/detmath.cpp
  src/core/die.cpp
  src/core/distribution.cpp
  src/core/levels.cpp
  src/core/match.cpp
  src/core/presets.cpp
  src/core/rng.cpp
  src/core/value.cpp
  src/core/variates.cpp
)
target_include_directories(dice_core PUBLIC include)
# No fused multiply-add contraction: detLog/detExp and the variates must
# round identically on every platform.
target_compile_options(dice_core PRIVATE ${DICE_WARNINGS} -ffp-contract=off)

# --- sim: pre-simulated dice rolls (Jolt Physics) -----------------------------
if(DICE_BUILD_SIM)
  # Bit-identical results natively and in WASM, so a roll can be replayed
  # anywhere from its throw seed.
  set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "")
  set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "")
  set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "")
  set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "")
  set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "")
  set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "")
  set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "")
  set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "")
  set(ENABLE_INSTALL OFF CACHE BOOL "")
  foreach(_jolt_compute JPH_USE_DX12 JPH_USE_VK JPH_USE_MTL JPH_USE_WGPU JPH_USE_CPU_COMPUTE)
    set(${_jolt_compute} OFF CACHE BOOL "")
  endforeach()
  add_subdirectory(third_party/JoltPhysics/Build EXCLUDE_FROM_ALL)

  add_library(dice_sim STATIC
    src/sim/labels.cpp
    src/sim/playback.cpp
    src/sim/roll_sim.cpp
    src/sim/shapes.cpp
    src/sim/trajectory.cpp
  )
  target_include_directories(dice_sim PUBLIC include)
  # Jolt stays private: the sim headers expose only plain structs.
  target_link_libraries(dice_sim PUBLIC dice_core PRIVATE Jolt)
  target_compile_options(dice_sim PRIVATE ${DICE_WARNINGS} -ffp-contract=off)
  if(EMSCRIPTEN)
    # Jolt's collision code (GJK/EPA) keeps large arrays on the stack and
    # overflows emscripten's 64 KB default. Jolt's own targets use 1 MB.
    target_link_options(dice_sim INTERFACE -sSTACK_SIZE=1048576)
  endif()

  # Turn flow at screen pace (bot timing, roll playback, reveal); headless.
  add_library(dice_app STATIC src/app/game_flow.cpp)
  target_include_directories(dice_app PUBLIC include)
  target_link_libraries(dice_app PUBLIC dice_core dice_sim)
  target_compile_options(dice_app PRIVATE ${DICE_WARNINGS})
endif()

# --- gfx (CPU side): meshes, camera, label atlas, light frustum; no GL --------
if(DICE_BUILD_GFX)
  set(GLM_BUILD_LIBRARY OFF CACHE BOOL "")
  set(GLM_BUILD_INSTALL OFF CACHE BOOL "")
  add_subdirectory(third_party/glm EXCLUDE_FROM_ALL)

  add_library(dice_gfx_cpu STATIC
    src/gfx/camera.cpp
    src/gfx/label_atlas.cpp
    src/gfx/mesh_data.cpp
    src/gfx/shadow.cpp
  )
  target_include_directories(dice_gfx_cpu PUBLIC include)
  # Only for Dear ImGui's copy of stb_truetype (header only; no ImGui link).
  target_include_directories(dice_gfx_cpu PRIVATE third_party/hello_imgui/external/imgui)
  target_link_libraries(dice_gfx_cpu PUBLIC glm::glm-header-only)
  target_compile_options(dice_gfx_cpu PRIVATE ${DICE_WARNINGS})
endif()

# --- headless CLI -------------------------------------------------------------
if(DICE_BUILD_CLI)
  add_executable(dice_cli src/cli/main.cpp src/cli/stats.cpp)
  target_link_libraries(dice_cli PRIVATE dice_core)
  target_compile_options(dice_cli PRIVATE ${DICE_WARNINGS})
  if(DICE_BUILD_SIM)
    target_link_libraries(dice_cli PRIVATE dice_sim)
    target_compile_definitions(dice_cli PRIVATE DICE_HAVE_SIM)
  endif()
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

  add_subdirectory(third_party/hello_imgui EXCLUDE_FROM_ALL)

  # gfx (GL side): shaders, GPU meshes, scene renderer. Uses hello_imgui's GL
  # loader and headers.
  add_library(dice_gfx STATIC
    src/gfx/gl_resources.cpp
    src/gfx/renderer.cpp
  )
  target_link_libraries(dice_gfx PUBLIC dice_gfx_cpu dice_sim hello_imgui)
  target_compile_options(dice_gfx PRIVATE ${DICE_WARNINGS})

  hello_imgui_add_app(dice_game src/app/main.cpp)
  # hello_imgui bundles its common assets (fonts) next to ours. We only use
  # DroidSans (the app loads no icon font), so drop the Font Awesome files:
  # 1.2 MB of the web download. The folder is hello_imgui's staging copy,
  # rebuilt at every configure; if its layout changes this removes nothing.
  set(_dice_common_assets ${CMAKE_CURRENT_BINARY_DIR}/tmp/dice_game_additional_common_assets_folder/fonts)
  file(REMOVE ${_dice_common_assets}/Font_Awesome_6_Free-Solid-900.otf ${_dice_common_assets}/fontawesome-webfont.ttf
       ${_dice_common_assets}/LICENSE-FontAwesome.txt)
  target_link_libraries(dice_game PRIVATE dice_core dice_sim dice_app dice_gfx)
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

  if(DICE_BUILD_SIM)
    add_executable(sim_tests tests/sim_tests.cpp)
    target_link_libraries(sim_tests PRIVATE dice_sim)
    target_compile_options(sim_tests PRIVATE ${DICE_WARNINGS})
    if(EMSCRIPTEN)
      target_link_options(sim_tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
      add_test(NAME sim_tests COMMAND node $<TARGET_FILE:sim_tests>)
    else()
      add_test(NAME sim_tests COMMAND sim_tests)
    endif()

    add_executable(app_tests tests/app_tests.cpp)
    target_link_libraries(app_tests PRIVATE dice_app)
    target_compile_options(app_tests PRIVATE ${DICE_WARNINGS})
    if(EMSCRIPTEN)
      target_link_options(app_tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
      add_test(NAME app_tests COMMAND node $<TARGET_FILE:app_tests>)
    else()
      add_test(NAME app_tests COMMAND app_tests)
    endif()
  endif()

  if(DICE_BUILD_GFX)
    add_executable(gfx_tests tests/gfx_tests.cpp)
    target_link_libraries(gfx_tests PRIVATE dice_gfx_cpu)
    if(TARGET dice_sim)
      # The real die shapes, for the mesh tests.
      target_link_libraries(gfx_tests PRIVATE dice_sim)
      target_compile_definitions(gfx_tests PRIVATE DICE_HAVE_SIM)
    endif()
    if(NOT EMSCRIPTEN)
      # The game's font, read straight from the submodule.
      target_compile_definitions(gfx_tests PRIVATE
        DICE_TEST_FONT="${CMAKE_CURRENT_SOURCE_DIR}/third_party/hello_imgui/hello_imgui_assets/fonts/DroidSans.ttf")
    endif()
    target_compile_options(gfx_tests PRIVATE ${DICE_WARNINGS})
    if(EMSCRIPTEN)
      target_link_options(gfx_tests PRIVATE -sENVIRONMENT=node -sALLOW_MEMORY_GROWTH=1)
      add_test(NAME gfx_tests COMMAND node $<TARGET_FILE:gfx_tests>)
    else()
      add_test(NAME gfx_tests COMMAND gfx_tests)
    endif()
  endif()
endif()

cmake_minimum_required(VERSION 3.20)
project(SpideyHDRecomp LANGUAGES C CXX)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Dependency checkouts
# By default the rt64, N64ModernRuntime and N64Recomp-src repositories are
# expected NEXT TO this source tree, e.g.:
#   VenomProject/SpideyHDRecomp   <- this repo
#   VenomProject/rt64
#   VenomProject/N64ModernRuntime
#   VenomProject/N64Recomp-src
# Override with -DVENOM_DEPS_DIR=<path> if they live somewhere else.
# ---------------------------------------------------------------------------
set(VENOM_DEPS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." CACHE PATH "Directory containing rt64, N64ModernRuntime and N64Recomp-src")
get_filename_component(VENOM_DEPS_DIR "${VENOM_DEPS_DIR}" ABSOLUTE)
set(VENOM_RT64_DIR "${VENOM_DEPS_DIR}/rt64")
set(VENOM_RUNTIME_DIR "${VENOM_DEPS_DIR}/N64ModernRuntime")
set(VENOM_RECOMP_DIR "${VENOM_DEPS_DIR}/N64Recomp-src")
set(VENOM_RECOMPILED_FUNCS_DIR "${VENOM_RECOMP_DIR}/RecompiledFuncs" CACHE PATH "Directory containing N64Recomp-generated funcs_*.c (generated from the user's own ROM, not committed)")
set(IMGUI_DIR "${VENOM_RT64_DIR}/src/contrib/imgui")

if(WIN32)
    set(SDL2_ROOT "${VENOM_RT64_DIR}/src/contrib/mupen64plus-win32-deps/SDL2-2.26.3")
elseif(UNIX AND NOT APPLE)
    set(RT64_SDL_WINDOW_VULKAN ON CACHE BOOL "" FORCE)
    find_package(SDL2 REQUIRED)
    find_package(Threads REQUIRED)
    find_package(Vulkan REQUIRED)
endif()

set(RT64_STATIC ON CACHE BOOL "" FORCE)
add_subdirectory("${VENOM_RT64_DIR}" "${CMAKE_BINARY_DIR}/rt64")
add_subdirectory("${VENOM_RUNTIME_DIR}" "${CMAKE_BINARY_DIR}/N64ModernRuntime")

file(GLOB SPIDEY_RECOMP_FUNCS "${VENOM_RECOMPILED_FUNCS_DIR}/*.c" "${VENOM_RECOMPILED_FUNCS_DIR}/*.cpp")
if(NOT SPIDEY_RECOMP_FUNCS)
    message(WARNING "No recompiled functions found in '${VENOM_RECOMPILED_FUNCS_DIR}'. "
                    "Run N64Recomp with spidey_launcher.toml and your own Spider-Man (USA) ROM first "
                    "(or set -DVENOM_RECOMPILED_FUNCS_DIR=...). SpideyLauncher can still be built.")
endif()

if(WIN32)
    link_directories("${SDL2_ROOT}/lib/x64")
endif()

add_executable(SpideyHDRecomp
    src/main.cpp
    src/spidey_hooks.cpp
    src/spidey_mips_exec.cpp
    src/spidey_input.cpp
    src/spidey_mempak.cpp
    src/spidey_menu.cpp
    src/spidey_interp.cpp
    src/spidey_bug_logger.cpp
    src/spidey_audio_out.cpp
    src/n_aspMain_recomp.cpp
    ${SPIDEY_RECOMP_FUNCS}
)
if(WIN32)
    target_sources(SpideyHDRecomp PRIVATE src/spidey_app.rc)
endif()

target_include_directories(SpideyHDRecomp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    "${VENOM_RUNTIME_DIR}/N64Recomp/include"
    "${VENOM_RECOMPILED_FUNCS_DIR}"
    "${VENOM_RUNTIME_DIR}/librecomp/include"
    "${VENOM_RUNTIME_DIR}/librecomp/src"
    "${VENOM_RUNTIME_DIR}/ultramodern/include"
    "${VENOM_RUNTIME_DIR}/thirdparty"
    "${VENOM_RUNTIME_DIR}/thirdparty/concurrentqueue"
    "${VENOM_RT64_DIR}/include"
    "${VENOM_RT64_DIR}/src"
    "${VENOM_RT64_DIR}/src/contrib"
    "${VENOM_RT64_DIR}/src/contrib/imgui"
    "${VENOM_RT64_DIR}/src/contrib/hlslpp/include"
    "${VENOM_RT64_DIR}/src/contrib/plume"
)

if(WIN32)
    target_include_directories(SpideyHDRecomp PRIVATE "${SDL2_ROOT}/include")
    target_link_libraries(SpideyHDRecomp PRIVATE dbghelp psapi winmm ole32 rt64 librecomp ultramodern "${SDL2_ROOT}/lib/x64/SDL2.lib" "${SDL2_ROOT}/lib/x64/SDL2main.lib")
    target_compile_definitions(SpideyHDRecomp PRIVATE NOMINMAX SDL_MAIN_HANDLED)
    target_compile_options(SpideyHDRecomp PRIVATE /TP /Zi)
    target_link_options(SpideyHDRecomp PRIVATE /DEBUG)
    add_custom_command(TARGET SpideyHDRecomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDL2_ROOT}/lib/x64/SDL2.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/SDL2.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/rt64/dxcompiler.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/dxcompiler.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/rt64/dxil.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/dxil.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VENOM_RT64_DIR}/src/contrib/fidelityfx_sdk_v24/signedbin/amd_fidelityfx_loader_vk.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/amd_fidelityfx_loader_vk.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VENOM_RT64_DIR}/src/contrib/fidelityfx_sdk_v24/signedbin/amd_fidelityfx_upscaler_vk.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/amd_fidelityfx_upscaler_vk.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VENOM_RT64_DIR}/src/contrib/fidelityfx_sdk_v24/signedbin/amd_fidelityfx_loader_dx12.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/amd_fidelityfx_loader_dx12.dll"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VENOM_RT64_DIR}/src/contrib/fidelityfx_sdk_v24/signedbin/amd_fidelityfx_upscaler_dx12.dll" "$<TARGET_FILE_DIR:SpideyHDRecomp>/amd_fidelityfx_upscaler_dx12.dll"
    )
elseif(UNIX AND NOT APPLE)
    set_source_files_properties(${SPIDEY_RECOMP_FUNCS} PROPERTIES COMPILE_OPTIONS "-Wno-unused-variable;-Wno-unused-but-set-variable;-Wno-unused-label;-Wno-sign-compare")
    set_source_files_properties(src/n_aspMain_recomp.cpp PROPERTIES COMPILE_OPTIONS "-msse4.1")
    target_include_directories(SpideyHDRecomp PRIVATE ${SDL2_INCLUDE_DIRS})
    target_compile_definitions(SpideyHDRecomp PRIVATE SDL_MAIN_HANDLED PLUME_SDL_VULKAN_ENABLED RT64_SDL_WINDOW_VULKAN)
    target_link_libraries(SpideyHDRecomp PRIVATE
        rt64
        librecomp
        ultramodern
        ${SDL2_LIBRARIES}
        Vulkan::Vulkan
        Threads::Threads
        ${CMAKE_DL_LIBS}
    )
    target_link_options(SpideyHDRecomp PRIVATE -rdynamic)
endif()

# ---------------------------------------------------------------------------
# Spider-Man (2000) ImGui/SDL2 Studio Launcher
# ---------------------------------------------------------------------------
add_executable(SpideyLauncher
    src/launcher.cpp
    src/spidey_input.cpp
    src/spidey_bug_logger.cpp
    src/spidey_updater.cpp
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdlrenderer2.cpp"
)
if(WIN32)
    set_target_properties(SpideyLauncher PROPERTIES WIN32_EXECUTABLE TRUE)
    target_sources(SpideyLauncher PRIVATE src/spidey_app.rc)
endif()
target_include_directories(SpideyLauncher PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    "${IMGUI_DIR}"
    "${IMGUI_DIR}/backends"
    "${VENOM_RT64_DIR}/src/contrib"
    "${VENOM_RT64_DIR}/src/contrib/nativefiledialog-extended/src/include"
    "${VENOM_RUNTIME_DIR}/thirdparty/json"
)
if(WIN32)
    target_include_directories(SpideyLauncher PRIVATE "${SDL2_ROOT}/include")
    target_link_libraries(SpideyLauncher PRIVATE
        nfd
        ole32
        uuid
        shell32
        winhttp
        dbghelp
        psapi
        "${SDL2_ROOT}/lib/x64/SDL2.lib"
        "${SDL2_ROOT}/lib/x64/SDL2main.lib"
    )
    target_compile_definitions(SpideyLauncher PRIVATE NOMINMAX SDL_MAIN_HANDLED)
    target_compile_options(SpideyLauncher PRIVATE /Zi)
    target_link_options(SpideyLauncher PRIVATE /DEBUG)
    add_custom_command(TARGET SpideyLauncher POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${SDL2_ROOT}/lib/x64/SDL2.dll" "$<TARGET_FILE_DIR:SpideyLauncher>/SDL2.dll"
    )
elseif(UNIX AND NOT APPLE)
    target_include_directories(SpideyLauncher PRIVATE ${SDL2_INCLUDE_DIRS})
    target_compile_definitions(SpideyLauncher PRIVATE SDL_MAIN_HANDLED)
    target_link_libraries(SpideyLauncher PRIVATE
        nfd
        ${SDL2_LIBRARIES}
        Threads::Threads
        ${CMAKE_DL_LIBS}
    )
    target_link_options(SpideyLauncher PRIVATE -rdynamic)
endif()

# Super-project for the fuzz build. DiligentFX only builds inside DiligentEngine's tree, so this plays that
# role: DiligentCore + DiligentTools + DiligentFX (this checkout), all from the cached copies under
# /opt/toolchains/deps, with no network (every FetchContent is redirected to a cached source dir).
cmake_minimum_required(VERSION 3.13)
project(DiligentFuzz C CXX)

set(DEPS /opt/toolchains/deps CACHE PATH "")
set(FX_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
# mayhem/lsan_off.cc (passed by build.sh) turns LeakSanitizer off in every harness binary; ASan/UBSan stay on.
if(NOT LSAN_OFF_SRC)
    set(LSAN_OFF_SRC "${CMAKE_CURRENT_LIST_DIR}/../lsan_off.cc")
endif()

set(FETCHCONTENT_FULLY_DISCONNECTED ON CACHE BOOL "" FORCE)
set(FETCHCONTENT_SOURCE_DIR_ENTT         ${DEPS}/entt-3.16.0/src CACHE PATH "" FORCE)
set(FETCHCONTENT_SOURCE_DIR_RADIENT_CURL ${DEPS}/curl-8.23.0/src CACHE PATH "" FORCE)
set(FETCHCONTENT_SOURCE_DIR_RADIENT_HTTPLIB ${DEPS}/httplib-0.28.0/src CACHE PATH "" FORCE)
set(FETCHCONTENT_SOURCE_DIR_ABSEIL-CPP   ${DEPS}/abseil-cpp-af5aede/src CACHE PATH "" FORCE)

# CPU-only: Radient's importers and asset manager need no graphics backend.
set(DILIGENT_NO_DIRECT3D11 ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_DIRECT3D12 ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_OPENGL     ON CACHE BOOL "" FORCE)
# Core refuses to configure with no backend; Vulkan stays enabled but is never built or linked (only the
# targets the harnesses depend on are built).
set(DILIGENT_NO_METAL      ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_WEBGPU     ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_ARCHIVER   ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_SUPER_RESOLUTION ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_RENDER_STATE_PACKAGER ON CACHE BOOL "" FORCE)
set(DILIGENT_NO_FORMAT_VALIDATION ON CACHE BOOL "" FORCE)
# UPSTREAM_TESTS=ON (the normal-flags build of upstream's gtest suite, mayhem/test.sh): enables googletest and
# DiligentFX's Tests/ tree (RadientTest). Only the RadientTest target is built, so Core/Tools tests are just configured.
option(UPSTREAM_TESTS "Configure upstream's gtest suites" OFF)
set(DILIGENT_BUILD_TESTS ${UPSTREAM_TESTS} CACHE BOOL "" FORCE)
set(DILIGENT_INSTALL_CORE OFF CACHE BOOL "" FORCE)
set(DILIGENT_INSTALL_TOOLS OFF CACHE BOOL "" FORCE)
set(DILIGENT_INSTALL_FX OFF CACHE BOOL "" FORCE)

add_subdirectory(${DEPS}/diligentcore/src  DiligentCore)
add_subdirectory(${DEPS}/diligenttools/src DiligentTools)
add_subdirectory(${FX_ROOT}                DiligentFX)

# Harnesses: one source, selected by FUZZ_KIND. The libFuzzer binary and a run-once -standalone reproducer.
add_library(standalone_main OBJECT $ENV{STANDALONE_FUZZ_MAIN})
set(HARNESS_LIBS Radient DiligentFX Diligent-Common Diligent-BasicPlatform Diligent-TargetPlatform
    Diligent-AssetLoader Diligent-TextureLoader Diligent-GraphicsTools Diligent-GraphicsEngine)
foreach(KIND obj gltf glb texture mesh sceneops)
    string(TOUPPER ${KIND} KIND_UC)
    if(KIND STREQUAL "mesh" OR KIND STREQUAL "sceneops")
        set(HARNESS_SRC ${CMAKE_CURRENT_LIST_DIR}/../fuzz_radient_api.cpp)
    else()
        set(HARNESS_SRC ${CMAKE_CURRENT_LIST_DIR}/../fuzz_radient.cpp)
    endif()
    foreach(VARIANT "" "-standalone")
        set(T fuzz_radient_${KIND}${VARIANT})
        if(VARIANT STREQUAL "")
            add_executable(${T} ${HARNESS_SRC} ${LSAN_OFF_SRC})
            target_link_options(${T} PRIVATE -fsanitize=fuzzer)
        else()
            add_executable(${T} ${HARNESS_SRC} ${LSAN_OFF_SRC} $<TARGET_OBJECTS:standalone_main>)
        endif()
        target_compile_definitions(${T} PRIVATE FUZZ_KIND_${KIND_UC}=1)
        target_include_directories(${T} PRIVATE ${FX_ROOT}/Tests/RadientTest/src ${FX_ROOT}/Tests/RadientCommon/include)
        target_link_libraries(${T} PRIVATE ${HARNESS_LIBS})
        set_target_properties(${T} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    endforeach()
endforeach()

# URI / resolver harness (no asset manager needed).
foreach(VARIANT "" "-standalone")
    set(T fuzz_radient_uri${VARIANT})
    if(VARIANT STREQUAL "")
        add_executable(${T} ${CMAKE_CURRENT_LIST_DIR}/../fuzz_radient_uri.cpp ${LSAN_OFF_SRC})
        target_link_options(${T} PRIVATE -fsanitize=fuzzer)
    else()
        add_executable(${T} ${CMAKE_CURRENT_LIST_DIR}/../fuzz_radient_uri.cpp ${LSAN_OFF_SRC} $<TARGET_OBJECTS:standalone_main>)
    endif()
    target_link_libraries(${T} PRIVATE ${HARNESS_LIBS})
    set_target_properties(${T} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
endforeach()

# Known-answer oracle run by mayhem/test.sh.
add_executable(radient_oracle ${CMAKE_CURRENT_LIST_DIR}/../radient_oracle.cpp ${LSAN_OFF_SRC})
target_include_directories(radient_oracle PRIVATE ${FX_ROOT}/Tests/RadientTest/src ${FX_ROOT}/Tests/RadientCommon/include)
target_link_libraries(radient_oracle PRIVATE ${HARNESS_LIBS})
set_target_properties(radient_oracle PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

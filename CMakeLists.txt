cmake_minimum_required(VERSION 3.24) # FetchContent FIND_PACKAGE_ARGS

# Detect top-level vs. bundled-as-a-subproject before our own project() call.
if(NOT DEFINED PROJECT_NAME)
    set(NOT_SUBPROJECT ON)
endif()

# C is enabled for the vendored Vulkan-Loader / GLFW sources (testbed only).
project(archimedes LANGUAGES CXX C VERSION 0.1.0)

# Default build release
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose Release or Debug" FORCE)
endif()

option(ARCHIMEDES_BUILD_TESTBED "Build the testbed executable" ${NOT_SUBPROJECT})
option(ARCHIMEDES_BUILD_TESTING "Build the unit/integration tests" ${NOT_SUBPROJECT})
option(ARCHIMEDES_BUILD_BENCHMARK "Build the benchmark executable" ${NOT_SUBPROJECT})
option(ARCHIMEDES_FORMAT "Provide clang-format format / format-check targets" ${NOT_SUBPROJECT})
set(ARCHIMEDES_MOLTENVK_LOG_LEVEL "1" CACHE STRING "MoltenVK MVK_CONFIG_LOG_LEVEL default for Archimedes-run executables: 0 none, 1 errors, 2 warnings, 3 info, 4 debug")
set(ARCHIMEDES_SANITIZE "" CACHE STRING "Sanitizers for the library, tests and benchmarks (not vendored deps), Clang/GCC: empty, or a comma list of thread, address, undefined, leak")
option(ARCHIMEDES_WARNINGS_AS_ERRORS "Treat compiler warnings in archimedes' own targets (not vendored deps) as errors (/WX, -Werror)" ${NOT_SUBPROJECT})

# Disable building in-source
if(CMAKE_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "Building in-source is not supported! Create a build dir and remove ${CMAKE_SOURCE_DIR}/CMakeCache.txt")
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_LIST_DIR}/cmake")

if(ARCHIMEDES_FORMAT)
    include(addclangformat)
endif()

# Vendored dependencies. Each add*.cmake prefers a system package, otherwise
# fetches a pinned release via FetchContent — archives cached under
# .cache/fetch/ (git-ignored), sources extracted into build/_deps.
# Shader compilation (addGlslang) + GLFW live with the testbed.
#
# acmVulkan defines the acm_require_vulkan_* / acm_stage_vulkan_runtime getters —
# Vulkan is the one dependency archimedes passes through to consumers. The library
# only needs the headers (the loader is an executable's concern); the getters
# persist after add_subdirectory, so a parent project reuses them version-locked.
include(acmVulkan)
acm_require_vulkan_headers()

# acm_embed_shaders(<target> ...) compiles a target's GLSL at build time and embeds the
# SPIR-V in it; like the getters above, a parent project calls it after add_subdirectory.
# Including it only defines the function: the compiler is found, or built, on the first call.
include(acmShaders)

# acm_sanitize(<target>) applies ARCHIMEDES_SANITIZE to archimedes' own targets only.
include(acmSanitize)
# acm_warnings(<target>) turns on compiler warnings (and ARCHIMEDES_WARNINGS_AS_ERRORS)
# for archimedes' own targets only.
include(acmWarnings)

set(SOURCE_FILES
    src/acmBuffer.cpp
    src/acmCommandBuffer.cpp
    src/acmCommandPool.cpp
    src/acmComputePipeline.cpp
    src/acmDescriptorSet.cpp
    src/acmDescriptorSetLayout.cpp
    src/acmDevice.cpp
    src/acmInstance.cpp
    src/acmLog.cpp
    src/acmPipeline.cpp
    src/acmRenderer.cpp
    src/acmRenderTarget.cpp
    src/acmRuntime.cpp
    src/acmSampler.cpp
    src/acmShader.cpp
    src/acmSurface.cpp
    src/acmSwapChain.cpp
    src/acmTexture.cpp
    src/acmVulkanInterop.cpp
    src/Platform.cpp
    src/PlatformLibrary.cpp
    
    src/vulkan/Buffer.cpp
    src/vulkan/CommandBuffer.cpp
    src/vulkan/CommandPool.cpp
    src/vulkan/ComputePipeline.cpp
    src/vulkan/Convert.cpp
    src/vulkan/DescriptorSet.cpp
    src/vulkan/DescriptorSetLayout.cpp
    src/vulkan/Device.cpp
    src/vulkan/Instance.cpp
    src/vulkan/Memory.cpp
    src/vulkan/Pipeline.cpp
    src/vulkan/PlatformSurface.cpp
    src/vulkan/Renderer.cpp
    src/vulkan/RenderTarget.cpp
    src/vulkan/Sampler.cpp
    src/vulkan/Shader.cpp
    src/vulkan/Surface.cpp
    src/vulkan/SwapChain.cpp
    src/vulkan/Texture.cpp
)

# A static library only needs the Vulkan *headers* to compile; the loader is a
# link-time concern of an eventual executable. See cmake/acmVulkan.cmake.
# CMAKE_DL_LIBS (libdl on older glibc, empty elsewhere) backs the directly loaded CPU
# driver (dlopen/dlsym).
set(LIBRARIES
    Vulkan::Headers
    ${CMAKE_DL_LIBS}
)

add_library(${PROJECT_NAME} STATIC ${SOURCE_FILES})
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_17)
target_link_libraries(${PROJECT_NAME} PUBLIC ${LIBRARIES})
target_include_directories(${PROJECT_NAME} PUBLIC include PRIVATE private)
target_compile_definitions(${PROJECT_NAME} PRIVATE ACM_MOLTENVK_LOG_LEVEL="${ARCHIMEDES_MOLTENVK_LOG_LEVEL}")
acm_warnings(${PROJECT_NAME})
acm_sanitize(${PROJECT_NAME})

if(ARCHIMEDES_BUILD_TESTBED)
    add_subdirectory(testbed)
endif()

if(ARCHIMEDES_BUILD_TESTING OR ARCHIMEDES_BUILD_BENCHMARK)
    include(addcatch2)
endif()

if(ARCHIMEDES_BUILD_TESTING)
    enable_testing() # must be at the project root for ctest to find tests
    add_subdirectory(test)
endif()

if(ARCHIMEDES_BUILD_BENCHMARK)
    add_subdirectory(bench)
endif()

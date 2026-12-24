cmake_minimum_required(VERSION 3.24)

project(archimedes-subproject-smoke LANGUAGES CXX)

if(NOT ARCHIMEDES_SOURCE_DIR)
	message(FATAL_ERROR "Set ARCHIMEDES_SOURCE_DIR to the Archimedes source tree")
endif()

add_subdirectory("${ARCHIMEDES_SOURCE_DIR}" archimedes)

# The library alone: a consumer that only compiles against archimedes.
add_executable(parent-smoke main.cpp)
target_link_libraries(parent-smoke PRIVATE archimedes)

# The runtime a consumer provisions itself. These calls run in this project's scope, so
# whatever archimedes' functions need (the CPU driver's pin among it) must reach them
# from here, not from archimedes' own directory scope.
acm_require_vulkan_runtime()
if(NOT ACM_SWIFTSHADER_ICD OR NOT ACM_SWIFTSHADER_LIB OR NOT ACM_SWIFTSHADER_LICENSES)
	message(FATAL_ERROR "the CPU driver (or its licence texts) did not reach the parent project")
endif()

# What this project would give notice of: every component archimedes supplied, each with its
# licence texts or the system package that carries them.
foreach(_id IN ITEMS VULKAN_HEADERS VULKAN_LOADER SWIFTSHADER)
	if(NOT _id IN_LIST ACM_VULKAN_COMPONENTS)
		message(FATAL_ERROR "ACM_VULKAN_COMPONENTS does not list ${_id}: ${ACM_VULKAN_COMPONENTS}")
	endif()
endforeach()
if(APPLE AND NOT MOLTENVK IN_LIST ACM_VULKAN_COMPONENTS)
	message(FATAL_ERROR "ACM_VULKAN_COMPONENTS does not list MOLTENVK: ${ACM_VULKAN_COMPONENTS}")
endif()
foreach(_id IN LISTS ACM_VULKAN_COMPONENTS)
	if(NOT ACM_${_id}_NAME OR NOT ACM_${_id}_SPDX)
		message(FATAL_ERROR "${_id} is exported without a name or a licence expression")
	endif()
	if(NOT ACM_${_id}_PACKAGE_DIR AND (NOT ACM_${_id}_VERSION OR NOT ACM_${_id}_LICENSES))
		message(FATAL_ERROR "${_id} was fetched, and is exported without a version or licence texts")
	endif()
	foreach(_license IN LISTS ACM_${_id}_LICENSES)
		if(NOT EXISTS "${_license}")
			message(FATAL_ERROR "${_id}'s licence text ${_license} does not exist")
		endif()
	endforeach()
endforeach()
if(NOT ACM_SWIFTSHADER_COMMIT)
	message(FATAL_ERROR "the CPU driver's manifest gave no upstream commit")
endif()

add_executable(parent-runtime-smoke runtime.cpp)
target_link_libraries(parent-runtime-smoke PRIVATE archimedes Vulkan::Loader)
acm_stage_vulkan_runtime(parent-runtime-smoke)

# The parent's own shader, compiled at build time and embedded in its binary. This call too
# runs in this project's scope, so the compiler must be found from here.
acm_embed_shaders(parent-runtime-smoke NAMESPACE smoke SHADERS smoke.comp)

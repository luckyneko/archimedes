# What a consumer needs to give notice of the third-party components acmVulkan.cmake supplies.
# acmVulkan.cmake includes this file and calls the functions below where it fetches or finds
# each component; a consumer includes nothing itself and reads the variables.
#
# ACM_VULKAN_COMPONENTS lists the ids of the components this configure fetched or found, out of
# VULKAN_HEADERS, VULKAN_LOADER, MOLTENVK and SWIFTSHADER, and each listed <id> has:
#   ACM_<id>_NAME         its name
#   ACM_<id>_VERSION      its version, empty when nothing states one
#   ACM_<id>_SPDX         its licence, as an SPDX expression
#   ACM_<id>_LICENSES     its licence files, as absolute paths (set by acmVulkan.cmake, which
#                         stages the drivers' texts from it; nothing here writes it)
#   ACM_<id>_NOTICE       how it is shipped: lines to print in a notice, or empty
#   ACM_<id>_PACKAGE_DIR  the system package that supplied it, whose own licence files carry its
#                         notice (LICENSES is then empty); empty when it was fetched
# SWIFTSHADER, when its build carries a manifest, also has ACM_SWIFTSHADER_COMMIT (upstream's) and
# ACM_SWIFTSHADER_PATCHES (the patches' file names, empty when it has none). A component the
# consumer supplied itself is not listed, and nor is a SwiftShader build with no licence texts.
# An unlisted id's variables mean nothing.

include_guard(GLOBAL)

# Emptied here so that they describe this configure and not an earlier one's cache.
set(ACM_VULKAN_COMPONENTS "" CACHE INTERNAL "Third-party Vulkan components archimedes supplied")
unset(ACM_SWIFTSHADER_COMMIT CACHE)
unset(ACM_SWIFTSHADER_PATCHES CACHE)

# Lists one component and exports what is known of it. Cache entries, because acmVulkan.cmake's
# getters run in archimedes' scope and in a parent's.
function(_acm_export_vulkan_component id name version spdx packageDir noticeLines)
	set(ACM_${id}_NAME "${name}" CACHE INTERNAL "")
	set(ACM_${id}_VERSION "${version}" CACHE INTERNAL "")
	set(ACM_${id}_SPDX "${spdx}" CACHE INTERNAL "")
	set(ACM_${id}_PACKAGE_DIR "${packageDir}" CACHE INTERNAL "")
	set(ACM_${id}_NOTICE "${noticeLines}" CACHE INTERNAL "")
	set(_components ${ACM_VULKAN_COMPONENTS} ${id})
	list(REMOVE_DUPLICATES _components)
	set(ACM_VULKAN_COMPONENTS "${_components}" CACHE INTERNAL "Third-party Vulkan components archimedes supplied")
endfunction()

# packageDir is the system package the headers came from, empty when they were fetched.
function(_acm_export_vulkan_headers version packageDir)
	_acm_export_vulkan_component(VULKAN_HEADERS "Vulkan-Headers" "${version}" "Apache-2.0 OR MIT" "${packageDir}" "")
endfunction()

function(_acm_export_vulkan_loader version)
	_acm_export_vulkan_component(VULKAN_LOADER "Vulkan-Loader" "${version}" "Apache-2.0" ""
		"This software uses the Khronos Vulkan loader, built from source, linked dynamically and unmodified.")
endfunction()

function(_acm_export_moltenvk version)
	_acm_export_vulkan_component(MOLTENVK "MoltenVK" "${version}" "Apache-2.0" ""
		"This software ships MoltenVK's prebuilt release dylib, unmodified, as its Vulkan driver on macOS.")
endfunction()

# Exports the SwiftShader build in the folder payload. The prebuilt's MANIFEST.txt names its
# release, the upstream commit it was built from and the patches applied to it, which Apache-2.0
# asks a modified build to state.
function(_acm_export_swiftshader payload)
	set(_release "")
	set(_notice "This software ships SwiftShader as its CPU Vulkan driver, staged beside it in vulkan/.")
	if(EXISTS "${payload}/MANIFEST.txt")
		set(_commit "")
		set(_patches "")
		file(STRINGS "${payload}/MANIFEST.txt" _manifest)
		foreach(_line IN LISTS _manifest)
			if(_line MATCHES "^  release +([^ ]+)")
				set(_release "${CMAKE_MATCH_1}")
			elseif(_line MATCHES "^  commit +([0-9a-f]+)")
				set(_commit "${CMAKE_MATCH_1}")
			elseif(_line MATCHES "^  ([0-9][0-9][0-9][0-9]-[^ ]+\\.patch)")
				list(APPEND _patches "${CMAKE_MATCH_1}")
			endif()
		endforeach()
		set(ACM_SWIFTSHADER_COMMIT "${_commit}" CACHE INTERNAL "")
		set(ACM_SWIFTSHADER_PATCHES "${_patches}" CACHE INTERNAL "")
		set(_built "built from upstream commit ${_commit}, with no patches applied.")
		if(_patches)
			list(JOIN _patches ", " _patches)
			set(_built "built from upstream commit ${_commit} and modified by ${_patches} (in that repository).")
		endif()
		set(_notice
			"This software ships SwiftShader as its CPU Vulkan driver, staged beside it in vulkan/: luckyneko/swiftshader-prebuilt ${_release},"
			"${_built}")
	endif()
	_acm_export_vulkan_component(SWIFTSHADER "SwiftShader" "${_release}" "Apache-2.0" "" "${_notice}")
endfunction()

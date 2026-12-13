cmake_minimum_required(VERSION 3.24)

project(Clug LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
	set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Put all executables in one folder
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

add_library(stb INTERFACE)
target_include_directories(stb SYSTEM INTERFACE vendor/stb)

# Code shared by all executables
add_library(clug_shared STATIC code/shared.cpp code/shared.hpp)
target_include_directories(clug_shared PUBLIC code)

if(MSVC)
	target_compile_definitions(clug_shared PUBLIC _CRT_SECURE_NO_WARNINGS)
	target_compile_options(clug_shared PUBLIC /W4)
else()
	target_compile_options(clug_shared PUBLIC -Wall -Wextra -Wno-missing-field-initializers)
endif()

# Font generator
add_executable(fontgen
	code/generator/main.cpp
	code/generator/stb_truetype.cpp
)
target_link_libraries(fontgen PRIVATE clug_shared stb)

# Software renderer
add_executable(fontrender
	code/renderer_sw/main.cpp
	code/renderer_sw/stb_image_write.cpp
)
target_link_libraries(fontrender PRIVATE clug_shared stb)

# Hardware renderer, needs slangc to compile its shaders
find_program(SLANGC_EXECUTABLE slangc)

if(NOT SLANGC_EXECUTABLE)
	message(WARNING "slangc not found, skipping fontrendersdl3. Install the Slang shader compiler to build it.")
	return()
endif()

message(STATUS "Using slangc: ${SLANGC_EXECUTABLE}")

include(FetchContent)

# SDL 3 (static)
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
	GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
	GIT_TAG        release-3.4.22
	GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(SDL3)

# SPIR-V is always built, the other formats default to their native platforms
option(CLUG_SHADERS_MSL "Build Metal shaders" ${APPLE})
option(CLUG_SHADERS_DXIL "Build DXIL shaders (slangc needs dxcompiler)" ${WIN32})

set(clugShaderDir ${CMAKE_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${clugShaderDir})

# Compiles one Slang entry point and embeds the result as a C header
# The header is <name>.<ext>.h and defines the array <name>_<ext>
function(clug_add_shader outHeaders source name entry stage target ext)
	set(blob ${clugShaderDir}/${name}.${ext})
	set(header ${blob}.h)
	set(extraArgs)
	if(target STREQUAL "spirv")
		# SDL3 creates a Vulkan 1.0 instance
		list(APPEND extraArgs -profile spirv_1_0 -warnings-disable 50011)
	elseif(target STREQUAL "dxil")
		list(APPEND extraArgs -profile sm_6_0 -DTARGET_DXIL)
	endif()

	add_custom_command(
		OUTPUT ${header}
		COMMAND ${SLANGC_EXECUTABLE} ${source} -entry ${entry} -stage ${stage} -target ${target} ${extraArgs} -o ${blob}
		COMMAND ${CMAKE_COMMAND} -DINPUT=${blob} -DOUTPUT=${header} -DNAME=${name}_${ext} -P ${CMAKE_SOURCE_DIR}/cmake/embed_file.cmake
		DEPENDS ${source} ${CMAKE_SOURCE_DIR}/cmake/embed_file.cmake
		COMMENT "Compiling shader ${name}.${ext}"
		VERBATIM
	)

	set(${outHeaders} ${${outHeaders}} ${header} PARENT_SCOPE)
endfunction()

set(clugShaderTargets "spirv:spv")
if(CLUG_SHADERS_MSL)
	list(APPEND clugShaderTargets "metal:msl")
endif()
if(CLUG_SHADERS_DXIL)
	list(APPEND clugShaderTargets "dxil:dxil")
endif()

set(clugShaderHeaders)
foreach(targetExt IN LISTS clugShaderTargets)
	string(REPLACE ":" ";" targetExt ${targetExt})
	list(GET targetExt 0 target)
	list(GET targetExt 1 ext)
	foreach(shader glyph background)
		set(source ${CMAKE_SOURCE_DIR}/code/renderer_sdl3/shaders/${shader}.slang)
		clug_add_shader(clugShaderHeaders ${source} ${shader}_vs vsMain vertex ${target} ${ext})
		clug_add_shader(clugShaderHeaders ${source} ${shader}_fs fsMain fragment ${target} ${ext})
	endforeach()
endforeach()

# SDL3 picks the GPU backend
add_executable(fontrendersdl3
	code/renderer_sdl3/main.cpp
	code/renderer_sdl3/shaders/glyph.slang
	code/renderer_sdl3/shaders/background.slang
	${clugShaderHeaders}
)
target_include_directories(fontrendersdl3 PRIVATE ${clugShaderDir})
target_compile_definitions(fontrendersdl3 PRIVATE
	$<$<BOOL:${CLUG_SHADERS_MSL}>:CLUG_SHADERS_MSL>
	$<$<BOOL:${CLUG_SHADERS_DXIL}>:CLUG_SHADERS_DXIL>
)
target_link_libraries(fontrendersdl3 PRIVATE clug_shared SDL3::SDL3-static)

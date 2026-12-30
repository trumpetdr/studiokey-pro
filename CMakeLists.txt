cmake_minimum_required(VERSION 3.24)
project(studiokey-pro VERSION 1.0.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(OBS_APP_PATH "Path to OBS.app on macOS for direct linking" "/Applications/OBS.app")

add_library(${PROJECT_NAME} MODULE
	src/plugin-main.c
	src/studiokey-filter.c
	src/studiokey-analyzer.c
	src/studiokey-analyzer.h
	src/studiokey-uvc-macos.c
	src/studiokey-uvc.h
)

if(APPLE)
	find_library(IOKIT_FRAMEWORK IOKit REQUIRED)
	find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
	target_link_libraries(${PROJECT_NAME} PRIVATE
		${IOKIT_FRAMEWORK}
		${COREFOUNDATION_FRAMEWORK}
	)
	set_target_properties(${PROJECT_NAME} PROPERTIES
		BUNDLE TRUE
		BUNDLE_EXTENSION "plugin"
		MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/cmake/macos/Info.plist.in"
		MACOSX_BUNDLE_BUNDLE_NAME "studiokey-pro"
		MACOSX_BUNDLE_GUI_IDENTIFIER "com.studiokey.pro.obs"
		MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
		MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
		PREFIX ""
	)

	# Copy shader and locale into Contents/Resources/
	set_source_files_properties(
		data/studiokey.effect
		PROPERTIES MACOSX_PACKAGE_LOCATION "Resources"
	)
	set_source_files_properties(
		data/locale/en-US.ini
		PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/locale"
	)
	target_sources(${PROJECT_NAME} PRIVATE
		data/studiokey.effect
		data/locale/en-US.ini
	)
endif()

find_package(libobs QUIET)
if(TARGET OBS::libobs)
	target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs m)
elseif(APPLE AND EXISTS "${OBS_APP_PATH}/Contents/Frameworks/libobs.framework/Versions/A/libobs")
	if(NOT DEFINED OBS_HEADERS_DIR)
		message(FATAL_ERROR "Pass -DOBS_HEADERS_DIR=/path/to/obs-studio/libobs when linking directly against OBS.app")
	endif()
	target_include_directories(${PROJECT_NAME} PRIVATE "${OBS_HEADERS_DIR}")
	target_link_libraries(${PROJECT_NAME} PRIVATE
		"${OBS_APP_PATH}/Contents/Frameworks/libobs.framework/Versions/A/libobs"
		m
	)
	target_link_options(${PROJECT_NAME} PRIVATE "-Wl,-rpath,@executable_path/../Frameworks")
else()
	message(FATAL_ERROR "libobs not found. Install OBS Studio or provide libobs_DIR.")
endif()

# Android only: third party libraries and the settings of the APK.
#
# Included from src/CMakeLists.txt.

include(FetchContent)

# Qt's settings of the parent directory are not for these
set(_fceux_automoc ${CMAKE_AUTOMOC})
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTORCC OFF)
set(CMAKE_AUTOUIC OFF)

# SDL2: sound output, gamepads and key codes. The window belongs to Qt.
set(SDL_SHARED   ON  CACHE BOOL "" FORCE)
set(SDL_STATIC   OFF CACHE BOOL "" FORCE)
set(SDL_TEST     OFF CACHE BOOL "" FORCE)
set(SDL_HIDAPI   OFF CACHE BOOL "" FORCE)   # would need the Bluetooth permission
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL2
	GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
	GIT_TAG        release-2.32.10
	GIT_SHALLOW    ON
)
FetchContent_MakeAvailable(SDL2)
FetchContent_GetProperties(SDL2 SOURCE_DIR FCEUX_SDL2_SOURCE_DIR)
set_target_properties(SDL2 PROPERTIES LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/sdl2)

# OpenSSL for Qt Network, which RetroAchievements needs for https
FetchContent_Declare(android_openssl
	GIT_REPOSITORY https://github.com/KDAB/android_openssl.git
	GIT_TAG        b71f1470962019bd89534a2919f5925f93bc5779
)
FetchContent_MakeAvailable(android_openssl)
FetchContent_GetProperties(android_openssl SOURCE_DIR FCEUX_ANDROID_OPENSSL_DIR)
include(${FCEUX_ANDROID_OPENSSL_DIR}/android_openssl.cmake)

set(CMAKE_AUTOMOC ${_fceux_automoc})
set(CMAKE_AUTORCC ${_fceux_automoc})
set(CMAKE_AUTOUIC ${_fceux_automoc})

set(FCEUX_ANDROID_VERSION_CODE 1       CACHE STRING "Number that has to grow with every published APK")
set(FCEUX_ANDROID_VERSION_NAME "2.8.1" CACHE STRING "Version shown to the user")

function(fceux_android_package target)
	# The Java half of SDL has to match the C half, so it is taken from the same checkout
	set(package_dir ${CMAKE_BINARY_DIR}/android-package)
	file(REMOVE_RECURSE ${package_dir})
	file(COPY ${CMAKE_SOURCE_DIR}/android/package/ DESTINATION ${package_dir})
	file(COPY ${FCEUX_SDL2_SOURCE_DIR}/android-project/app/src/main/java/org/libsdl
		DESTINATION ${package_dir}/src/org)
	file(COPY ${CMAKE_SOURCE_DIR}/output/palettes ${CMAKE_SOURCE_DIR}/output/luaScripts
		DESTINATION ${package_dir}/assets)

	set_target_properties(${target} PROPERTIES
		QT_ANDROID_PACKAGE_SOURCE_DIR ${package_dir}
		QT_ANDROID_MIN_SDK_VERSION    28
		QT_ANDROID_TARGET_SDK_VERSION 34
		QT_ANDROID_VERSION_CODE       ${FCEUX_ANDROID_VERSION_CODE}
		QT_ANDROID_VERSION_NAME       ${FCEUX_ANDROID_VERSION_NAME}
	)
	set_property(TARGET ${target} APPEND PROPERTY
		QT_ANDROID_EXTRA_LIBS ${CMAKE_BINARY_DIR}/sdl2/libSDL2.so)
	add_android_openssl_libraries(${target})
endfunction()

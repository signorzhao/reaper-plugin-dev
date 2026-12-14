cmake_minimum_required(VERSION 3.10)
project(enz_ReaperTools)

# Set C++ standard
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED True)

# Set the library prefix, which is common for both platforms
set(CMAKE_SHARED_LIBRARY_PREFIX "reaper_")

# Define common source files
set(SOURCE_FILES
    src/main.cpp
    src/pluginpilot.cpp
)

# Define common include directories
include_directories(
    vendor/reaper-sdk-main/sdk
    vendor/reaper-sdk-main/reaper-plugins
    vendor/WDL-main/WDL
)

# --- Platform-specific configuration ---
if(APPLE)
    # macOS specific settings
    set(CMAKE_SHARED_LIBRARY_SUFFIX ".dylib")
    add_definitions(-DSWELL_PROVIDED_BY_APP -D_REAPER_PLUGIN_NO_INCLUDE_LOWLEVEL_FUNCTIONS)

    # SWELL provided by REAPER; use modstub to resolve SWELL API pointers
    include_directories(vendor/WDL-main/WDL/swell)
    list(APPEND SOURCE_FILES
        src/pluginpilot_swell_dlg.cpp
        vendor/WDL-main/WDL/swell/swell-modstub.mm
    )

    # Find and set link libraries for macOS
    find_library(COCOA_LIB Cocoa)
    find_library(ICARBON_LIB Carbon)
    find_library(IOKIT_LIB IOKit)
    set(LINK_LIBS ${COCOA_LIB} ${ICARBON_LIB} ${IOKIT_LIB})

elseif(WIN32)
    # Windows specific settings
    set(CMAKE_SHARED_LIBRARY_SUFFIX ".dll")
    # Native Win32 windowing; UTF-8 source strings for Chinese UI labels
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
    set(LINK_LIBS user32 gdi32)

elseif(UNIX)
    # Linux: SWELL provided by REAPER (same approach as macOS).
    # Compiles without GTK; GUI works when loaded inside REAPER.
    set(CMAKE_SHARED_LIBRARY_SUFFIX ".so")
    add_definitions(-DSWELL_PROVIDED_BY_APP -D_REAPER_PLUGIN_NO_INCLUDE_LOWLEVEL_FUNCTIONS)
    include_directories(vendor/WDL-main/WDL/swell)
    list(APPEND SOURCE_FILES
        src/pluginpilot_swell_dlg.cpp
        vendor/WDL-main/WDL/swell/swell-modstub-generic.cpp
    )
    set(LINK_LIBS ${CMAKE_DL_LIBS})
endif()

# Create the shared library (plugin) with explicit name
add_library(enz_ReaperTools SHARED ${SOURCE_FILES})

# Link platform-specific libraries
if(APPLE)
    target_link_libraries(enz_ReaperTools ${LINK_LIBS})
elseif(WIN32)
    target_link_libraries(enz_ReaperTools ${LINK_LIBS})
elseif(UNIX)
    target_link_libraries(enz_ReaperTools ${LINK_LIBS})
endif()

# Installation steps (optional, but good practice)
install(TARGETS enz_ReaperTools
    LIBRARY DESTINATION ${CMAKE_BINARY_DIR}
)

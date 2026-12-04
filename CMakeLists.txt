cmake_minimum_required(VERSION 3.20)
project(FamiTracker VERSION 0.4.6 LANGUAGES C CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL3 REQUIRED IMPORTED_TARGET sdl3)

# Core FamiTracker Engine (APU + Blip_Buffer + FFT + resampler + Tracker Engine + Compilers/Exporters)
set(FT_CORE_SOURCES
    # APU & Sound Emulation
    Source/APU/APU.CPP
    Source/APU/DPCM.CPP
    Source/APU/FDS.CPP
    Source/APU/FDSSound.cpp
    Source/APU/MMC5.CPP
    Source/APU/Mixer.cpp
    Source/APU/N163.CPP
    Source/APU/Noise.cpp
    Source/APU/S5B.cpp
    Source/APU/Square.cpp
    Source/APU/Triangle.cpp
    Source/APU/VRC6.CPP
    Source/APU/VRC7.cpp
    Source/APU/emu2149.c
    Source/APU/emu2413.c

    # DSP
    Source/Blip_Buffer/Blip_Buffer.cpp
    Source/FFT/Fft.cpp
    Source/resampler/resample.cpp
    Source/resampler/sinc.cpp

    # Tracker Engine, Document, Channels, Instruments, SoundGen, Compilers & Exporters
    Source/ChannelHandler.cpp
    Source/ChannelMap.cpp
    Source/Channels2A03.cpp
    Source/ChannelsFDS.cpp
    Source/ChannelsMMC5.cpp
    Source/ChannelsN163.cpp
    Source/ChannelsS5B.cpp
    Source/ChannelsVRC6.cpp
    Source/ChannelsVRC7.cpp
    Source/Chunk.cpp
    Source/ChunkRenderBinary.cpp
    Source/ChunkRenderText.cpp
    Source/Compiler.cpp
    Source/DocumentFile.cpp
    Source/DSample.cpp
    Source/FamiTrackerDoc.cpp
    Source/Instrument.cpp
    Source/Instrument2A03.cpp
    Source/InstrumentFDS.cpp
    Source/InstrumentN163.cpp
    Source/InstrumentS5B.cpp
    Source/InstrumentVRC6.cpp
    Source/InstrumentVRC7.cpp
    Source/PatternCompiler.cpp
    Source/PatternData.cpp
    Source/Sequence.cpp
    Source/Settings.cpp
    Source/SoundGen.cpp
    Source/TextExporter.cpp
    Source/TrackerChannel.cpp

    # macOS Platform Compatibility Layer
    platform/macos/mfc_compat.cpp
    platform/macos/WaveFile_macos.cpp
    platform/macos/DirectSound_macos.cpp
    platform/macos/PlatformHost.cpp
)

# Force .CPP files to compile as C++
set_source_files_properties(
    Source/APU/APU.CPP
    Source/APU/DPCM.CPP
    Source/APU/FDS.CPP
    Source/APU/MMC5.CPP
    Source/APU/N163.CPP
    Source/APU/VRC6.CPP
    PROPERTIES LANGUAGE CXX
)

add_library(famitracker_core STATIC ${FT_CORE_SOURCES})

target_include_directories(famitracker_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/Source
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/macos
)

target_compile_definitions(famitracker_core PUBLIC
    RELEASE_BUILD
)

target_compile_options(famitracker_core PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-deprecated-declarations -Wno-narrowing -Wno-c++11-narrowing -Wno-writable-strings -Wno-sign-compare -Wno-switch -Wno-unused-variable -Wno-reorder -Wno-invalid-source-encoding -Wno-format-security -Wno-unknown-pragmas>
    $<$<COMPILE_LANGUAGE:C>:-Wno-deprecated-declarations -Wno-sign-compare -Wno-unused-variable -Wno-unknown-pragmas>
)

target_link_libraries(famitracker_core PUBLIC PkgConfig::SDL3)

# CLI player & exporter
add_executable(famitracker-cli app/cli_main.cpp)
target_link_libraries(famitracker-cli PRIVATE famitracker_core)

# Native macOS Desktop App (Cocoa / AppKit + CoreGraphics)
if(APPLE)
    add_executable(FamiTracker MACOSX_BUNDLE
        app/macos_app.mm
    )
    set_target_properties(FamiTracker PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "FamiTracker"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.famitracker.macos"
        MACOSX_BUNDLE_BUNDLE_VERSION "0.4.6"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.4.6"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/platform/macos/Info.plist.in"
    )
    target_compile_options(FamiTracker PRIVATE -fobjc-arc)
    target_link_libraries(FamiTracker PRIVATE
        famitracker_core
        "-framework Cocoa"
        "-framework QuartzCore"
        "-framework UniformTypeIdentifiers"
    )
    target_compile_definitions(FamiTracker PRIVATE
        FT_DEFAULT_DEMO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/binary/Demo songs"
    )

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/binary/Demo songs")
        add_custom_command(TARGET FamiTracker POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/binary/Demo songs"
                "$<TARGET_BUNDLE_CONTENT_DIR:FamiTracker>/Resources/Demo songs"
            COMMENT "Bundling Demo songs into FamiTracker.app/Contents/Resources"
        )
    endif()
endif()

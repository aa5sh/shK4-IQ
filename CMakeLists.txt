cmake_minimum_required(VERSION 3.21)
project(shK4IQ VERSION 0.26.0 LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
  set(CMAKE_OBJCXX_STANDARD 20)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

if(CMAKE_CONFIGURATION_TYPES)
  # Programs beside their data files, as with a single configuration.
  foreach(config ${CMAKE_CONFIGURATION_TYPES})
    string(TOUPPER ${config} config)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config} ${PROJECT_BINARY_DIR})
  endforeach()
endif()

option(RELEASE_LIBS "Use the libraries from tools/build_deps.sh" OFF)
if(RELEASE_LIBS)
  set(DEPS ${PROJECT_SOURCE_DIR}/deps/macos)
  if(WIN32)
    set(DEPS ${PROJECT_SOURCE_DIR}/deps/windows)
  elseif(NOT APPLE)
    set(DEPS ${PROJECT_SOURCE_DIR}/deps/linux)
  endif()
  if(NOT EXISTS ${DEPS}/VERSIONS)
    message(FATAL_ERROR "Run tools/build_deps.sh first")
  endif()
  list(PREPEND CMAKE_PREFIX_PATH ${DEPS} ${DEPS}/qt ${DEPS}/onnxruntime)
  list(APPEND CMAKE_IGNORE_PREFIX_PATH /opt/homebrew /usr/local)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Multimedia Network Sql Widgets Concurrent)
find_package(Qt6Keychain QUIET)   # optional: enables "Remember password"

# RNNoise (BSD). Weights are a binary resource instead of 75 MB of C source.
add_library(rnnoise STATIC
  third_party/rnnoise/src/denoise.c third_party/rnnoise/src/rnn.c third_party/rnnoise/src/nnet.c
  third_party/rnnoise/src/nnet_default.c third_party/rnnoise/src/celt_lpc.c
  third_party/rnnoise/src/kiss_fft.c third_party/rnnoise/src/pitch.c
  third_party/rnnoise/src/parse_lpcnet_weights.c third_party/rnnoise/src/rnnoise_data.c
  third_party/rnnoise/src/rnnoise_tables.c)
target_include_directories(rnnoise PUBLIC third_party/rnnoise/include PRIVATE third_party/rnnoise/src)
target_compile_definitions(rnnoise PRIVATE USE_WEIGHTS_FILE)

# libspecbleach (LGPL-2.1), only if FFTW (GPL) is installed.
option(ENABLE_SPECBLEACH "Include the SpecBleach noise reducer" ON)
find_path(FFTW3_INCLUDE fftw3.h)
find_library(FFTW3F_LIBRARY fftw3f)
if(ENABLE_SPECBLEACH AND FFTW3_INCLUDE AND FFTW3F_LIBRARY)
  file(GLOB_RECURSE SPECBLEACH_SOURCES CONFIGURE_DEPENDS third_party/libspecbleach/src/*.c)
  add_library(specbleach STATIC ${SPECBLEACH_SOURCES})
  target_include_directories(specbleach PUBLIC third_party/libspecbleach/include
    PRIVATE third_party/libspecbleach/src ${FFTW3_INCLUDE})
  target_link_libraries(specbleach PRIVATE ${FFTW3F_LIBRARY})
endif()
# CW decoders: ggmorse (MIT) and, if ONNX Runtime is installed, DeepCW (AGPL-3.0).
add_library(ggmorse STATIC third_party/ggmorse/src/ggmorse.cpp third_party/ggmorse/src/resampler.cpp)
target_include_directories(ggmorse PUBLIC third_party/ggmorse/include PRIVATE third_party/ggmorse/src)
if(RELEASE_LIBS)
  # The official builds have no usable CMake files.
  find_path(ONNX_INCLUDE onnxruntime_cxx_api.h REQUIRED)
  find_library(ONNX_LIBRARY onnxruntime REQUIRED)
  add_library(onnxruntime::onnxruntime INTERFACE IMPORTED)
  target_include_directories(onnxruntime::onnxruntime INTERFACE ${ONNX_INCLUDE})
  target_link_libraries(onnxruntime::onnxruntime INTERFACE ${ONNX_LIBRARY})
else()
  find_package(onnxruntime CONFIG QUIET)
endif()
if(TARGET onnxruntime::onnxruntime)
  add_library(deepcw STATIC third_party/deepcw/DeepCwEngine.cpp third_party/deepcw/DeepCwCommitter.cpp)
  target_include_directories(deepcw PUBLIC third_party/deepcw)
  target_compile_definitions(deepcw PUBLIC HAVE_ONNX)
  target_link_libraries(deepcw PUBLIC onnxruntime::onnxruntime)
else()
  message(STATUS "ONNX Runtime not found; the CW skimmer will offer only ggmorse")
endif()
# FT8, FT4 (Apache-2.0) and RTTY (GPL-3.0) decoders from shDigital. The skimmer brings its own threads.
add_library(shdigital STATIC third_party/shdigital/ShDigiDecoderCore.c third_party/shdigital/RttyDemodulator.cpp
  third_party/shdigital/Baudot.cpp)
target_include_directories(shdigital PUBLIC third_party/shdigital)
target_compile_definitions(shdigital PUBLIC SHDIGI_DECODER_STATIC PRIVATE SHDIGI_DECODER_NO_THREADS)
foreach(lib rnnoise specbleach ggmorse deepcw shdigital)
  if(TARGET ${lib})
    set_target_properties(${lib} PROPERTIES AUTOMOC OFF)
    target_compile_options(${lib} PRIVATE -w $<$<NOT:$<BOOL:${MSVC}>>:-O3>)
  endif()
endforeach()

# Speech to text
add_subdirectory(third_party/whisper EXCLUDE_FROM_ALL)
foreach(lib whisper ggml ggml-base ggml-cpu ggml-metal)
  if(TARGET ${lib})
    set_target_properties(${lib} PROPERTIES AUTOMOC OFF)
    target_compile_options(${lib} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX,OBJC,OBJCXX>:-w> $<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<BOOL:${MSVC}>>>:-O3>)
  endif()
endforeach()

# Everything that does not need a GUI, so it can be tested headless.
add_library(k4core STATIC
  src/net/IqProtocol.cpp src/net/IqProtocol.h
  src/net/ScramClient.cpp src/net/ScramClient.h
  src/net/IqClient.cpp src/net/IqClient.h
  src/net/CatClient.cpp src/net/CatClient.h
  src/net/IqRecording.cpp src/net/IqRecording.h src/net/RecordingRecovery.cpp src/net/RecordingRecovery.h
  src/net/SpotServer.cpp src/net/SpotServer.h src/net/SpotCenter.cpp src/net/SpotCenter.h
  src/net/ConnectionHistory.cpp src/net/ConnectionHistory.h
  src/net/PskReporter.cpp src/net/PskReporter.h src/net/OwnReports.cpp src/net/OwnReports.h src/net/SpotFilter.cpp src/net/SpotFilter.h src/net/Bands.h src/net/BandPlan.h
  src/net/ClusterClient.cpp src/net/ClusterClient.h src/net/PotaClient.cpp src/net/PotaClient.h
  src/log/Geo.cpp src/log/Geo.h src/log/Countries.cpp src/log/Countries.h src/log/LogBook.cpp src/log/LogBook.h
  src/dsp/Fft.h
  src/dsp/Demodulator.cpp src/dsp/ToneFilters.cpp src/dsp/Demodulator.h
  src/dsp/NoiseBlanker.cpp src/dsp/NoiseBlanker.h
  src/dsp/WidebandBlanker.cpp src/dsp/WidebandBlanker.h src/dsp/IqConditioner.h
  src/dsp/NoiseReducer.cpp src/dsp/NoiseReducer.h src/dsp/WdspNnr.cpp
  src/dsp/AudioChain.cpp src/dsp/AudioChain.h src/dsp/AudioSpectrum.h
  src/dsp/Diversity.cpp src/dsp/Diversity.h src/dsp/Equalizer.cpp src/dsp/Equalizer.h src/dsp/Squelch.cpp src/dsp/Squelch.h
  src/audio/AudioEngine.cpp src/audio/AudioEngine.h src/audio/AudioRecorder.cpp src/audio/AudioRecorder.h
  src/dsp/SpectrumAnalyzer.cpp src/dsp/SpectrumAnalyzer.h
  src/dsp/SnapToSignal.cpp src/dsp/SnapToSignal.h
  src/dsp/SpectrumEngine.h src/dsp/ClearFrequency.cpp src/dsp/ClearFrequency.h
  src/dsp/BandActivity.cpp src/dsp/BandActivity.h
  src/cw/BeaconMonitor.cpp src/cw/BeaconMonitor.h
  src/cw/CwDecoder.cpp src/cw/CwDecoder.h src/cw/CwModel.cpp src/cw/CwModel.h
  src/cw/SignalFinder.cpp src/cw/SignalFinder.h src/cw/SkimChannel.cpp src/cw/SkimChannel.h
  src/cw/SkimmerSpot.h src/cw/Fir.h src/cw/AudioChannel.cpp src/cw/AudioChannel.h
  src/cw/RttyFinder.cpp src/cw/RttyFinder.h src/cw/DigitalSkimmer.cpp src/cw/DigitalSkimmer.h
  src/cw/CallTracker.cpp src/cw/CallTracker.h src/cw/CwSkimmer.cpp src/cw/CwSkimmer.h
  src/cw/PileupTracker.cpp src/cw/PileupTracker.h
  src/cw/Psk31.cpp src/cw/Psk31.h src/cw/PskFinder.cpp src/cw/PskFinder.h
  src/cw/SuperCheckPartial.cpp src/cw/SuperCheckPartial.h
  src/voice/VoicePhrase.h src/voice/VoiceFilter.cpp src/voice/VoiceFilter.h src/voice/VoiceReader.cpp src/voice/VoiceReader.h src/voice/Transcriber.cpp src/voice/Transcriber.h src/voice/SpeechModel.cpp src/voice/SpeechModel.h)
set_source_files_properties(src/cw/SkimChannel.cpp src/cw/AudioChannel.cpp src/cw/RttyFinder.cpp src/cw/Psk31.cpp src/cw/PskFinder.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<BOOL:${MSVC}>,/fp:fast,-O3;-ffast-math>")
target_include_directories(k4core PUBLIC src)
target_link_libraries(k4core PUBLIC Qt6::Core Qt6::Network Qt6::Multimedia PRIVATE Qt6::Sql rnnoise ggmorse shdigital whisper)
if(TARGET deepcw)
  target_link_libraries(k4core PRIVATE deepcw)
endif()
add_library(wdsp_nnr STATIC third_party/wdsp/nnet.c third_party/wdsp/nnio.c)
target_include_directories(wdsp_nnr PUBLIC third_party/wdsp)
target_compile_options(wdsp_nnr PRIVATE "$<$<NOT:$<BOOL:${MSVC}>>:-O3>")
target_link_libraries(k4core PRIVATE wdsp_nnr)
qt_add_resources(k4core "wdsp_models" PREFIX "/wdsp" BASE third_party/wdsp
  OPTIONS -no-compress
  FILES third_party/wdsp/model0.bin third_party/wdsp/model1.bin
        third_party/wdsp/model2.bin third_party/wdsp/model3.bin)
qt_add_resources(k4core "rnnoise_weights" PREFIX "/rnnoise" BASE third_party/rnnoise
  FILES third_party/rnnoise/weights.bin)
qt_add_resources(k4core "country_files" PREFIX "/country-files" BASE third_party/country-files
  FILES third_party/country-files/cty.csv)
qt_add_resources(k4core "world_map" PREFIX "/natural-earth" BASE third_party/natural-earth
  FILES third_party/natural-earth/world.txt)
if(TARGET specbleach)
  target_link_libraries(k4core PRIVATE specbleach)
  target_compile_definitions(k4core PRIVATE HAVE_SPECBLEACH)
endif()
if(NOT MSVC)
  target_compile_options(k4core PRIVATE -Wall -Wextra)
endif()

# DeepFilterNet 3 (MIT/Apache-2.0), if tools/build_deepfilter.sh has been run.
set(DEEPFILTER_DIR ${PROJECT_SOURCE_DIR}/deps/deepfilter)
set(DEEPFILTER_LIBRARY ${DEEPFILTER_DIR}/libdeepfilter.a)
if(WIN32)
  set(DEEPFILTER_LIBRARY ${DEEPFILTER_DIR}/deepfilter.lib)
endif()
if(EXISTS ${DEEPFILTER_LIBRARY})
  target_link_libraries(k4core PRIVATE ${DEEPFILTER_LIBRARY})
  if(WIN32)
    target_link_libraries(k4core PRIVATE advapi32 bcrypt dbghelp ntdll synchronization userenv ws2_32)     # what Rust uses
  elseif(NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(k4core PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
  endif()
  target_compile_definitions(k4core PRIVATE HAVE_DEEPFILTER)
  # Beside the tests; the app carries its own.
  configure_file(${DEEPFILTER_DIR}/DeepFilterNet3_onnx.tar.gz ${PROJECT_BINARY_DIR} COPYONLY)
  set(DEEPFILTER_RESOURCE ${DEEPFILTER_DIR}/DeepFilterNet3_onnx.tar.gz)
  set_source_files_properties(${DEEPFILTER_RESOURCE} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
else()
  message(STATUS "DeepFilterNet not built; run tools/build_deepfilter.sh to include it")
endif()

set(APP_ICON ${PROJECT_SOURCE_DIR}/assets/shK4-IQ.icns)
set_source_files_properties(${APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
if(APPLE)
  set(NOTIFIER src/ui/Notifier.mm src/ui/Notifier.h)
  set_source_files_properties(src/ui/Notifier.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  link_libraries("-framework Foundation" "-framework UserNotifications")
else()
  set(NOTIFIER src/ui/Notifier.cpp src/ui/Notifier.h)
  if(WIN32)
    enable_language(RC)
    set(APP_ICON assets/shK4-IQ.rc)
  endif()
endif()
add_executable(shK4-IQ WIN32 MACOSX_BUNDLE ${APP_ICON}
  src/main.cpp
  src/ui/MainWindow.cpp src/ui/MainWindow.h src/ui/FilterPresets.cpp src/ui/DspPanel.cpp src/ui/DspPanel.h src/ui/Diagnostics.cpp src/ui/HistoryView.cpp src/ui/HistoryView.h src/ui/AudioScope.cpp src/ui/AudioScope.h src/ui/Updates.cpp src/ui/Preferences.cpp src/ui/RecordingBrowser.cpp src/ui/RecordingBrowser.h
  src/ui/PanadapterWidget.cpp src/ui/PanadapterWidget.h
  src/ui/ActivityPanel.cpp src/ui/ActivityPanel.h src/ui/BeaconPanel.cpp src/ui/BeaconPanel.h src/ui/MapPanel.cpp src/ui/MapPanel.h src/ui/VoicePanel.cpp src/ui/VoicePanel.h src/ui/WorldMap.cpp src/ui/WorldMap.h src/ui/ClearPanel.cpp src/ui/ClearPanel.h src/ui/MemoryPanel.cpp src/ui/MemoryPanel.h src/ui/PileupPanel.cpp src/ui/PileupPanel.h src/ui/MessagePanel.cpp src/ui/MessagePanel.h src/ui/EqualizerPanel.cpp src/ui/EqualizerPanel.h
  src/ui/HeardByPanel.cpp src/ui/HeardByPanel.h src/ui/SkimmerPanel.cpp src/ui/SkimmerPanel.h src/ui/DecodedLine.h src/ui/SpotDialog.cpp src/ui/SpotDialog.h
  src/ui/VfoPanel.cpp src/ui/VfoPanel.h src/ui/FlowLayout.h
  ${NOTIFIER} ${DEEPFILTER_RESOURCE})
target_link_libraries(shK4-IQ PRIVATE k4core Qt6::Gui Qt6::Widgets Qt6::Concurrent)
target_compile_definitions(shK4-IQ PRIVATE APP_VERSION="${PROJECT_VERSION}")
if(NOT APPLE)
  qt_add_resources(shK4-IQ "icon" PREFIX "/" BASE assets FILES assets/shK4-IQ.png)
endif()
if(Qt6Keychain_FOUND)
  target_link_libraries(shK4-IQ PRIVATE Qt6Keychain::Qt6Keychain)
  target_compile_definitions(shK4-IQ PRIVATE HAVE_KEYCHAIN)
endif()
set_target_properties(shK4-IQ PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST ${PROJECT_SOURCE_DIR}/cmake/Info.plist.in
  MACOSX_BUNDLE_GUI_IDENTIFIER com.aa5sh.shk4iq
  MACOSX_BUNDLE_BUNDLE_NAME shK4-IQ
  MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
  MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION})

include(CTest)
if(BUILD_TESTING)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_executable(core_test tests/core_test.cpp)
  target_link_libraries(core_test PRIVATE k4core Qt6::Test)
  target_compile_definitions(core_test PRIVATE
    PYTHON="${Python3_EXECUTABLE}" K4SIM="${PROJECT_SOURCE_DIR}/tools/k4sim.py")
  # One CTest entry per case, so "ctest -j8" runs the slow network cases together.
  foreach(case scramMatchesRfc7677 scramRejectsWeakParameters decodesAllWidths
      toneLandsOnFrequencyAndLevel parsesCat streamsBothReceivers wrongPasswordStopsAndDoesNotRetry
      changedCertificateIsRefused secondClientWaitsThenTakesOver catAutoInfoAndTuning remembersTheConnection catPushesWithoutPolling catResubscribes
      catDropsPendingChangesOnTransmit catProtectsBeacons catSetsModeAndFilter catSplitsAndOffsets catSendsAndStopsMessages filterEdgesBecomeWidthAndPitch)
    add_test(NAME ${case} COMMAND core_test ${case})
    set_tests_properties(${case} PROPERTIES TIMEOUT 60 FAIL_REGULAR_EXPRESSION "QWARN")
  endforeach()

  add_executable(dsp_test tests/dsp_test.cpp)
  target_link_libraries(dsp_test PRIVATE k4core Qt6::Test)
  add_test(NAME dsp_test COMMAND dsp_test)

  add_executable(spot_test tests/spot_test.cpp)
  target_link_libraries(spot_test PRIVATE k4core Qt6::Sql Qt6::Test)
  add_test(NAME spot_test COMMAND spot_test)

  add_executable(voice_test tests/voice_test.cpp)
  target_link_libraries(voice_test PRIVATE k4core Qt6::Test)
  add_test(NAME voice_test COMMAND voice_test)

  add_executable(cw_test tests/cw_test.cpp)
  target_link_libraries(cw_test PRIVATE k4core Qt6::Test)
  foreach(case followsAPileup skimsACrowdedBand)          # the slow ones, beside the rest
    add_test(NAME ${case} COMMAND cw_test ${case})
  endforeach()
  add_test(NAME cw_test COMMAND cw_test)
  set_tests_properties(cw_test PROPERTIES ENVIRONMENT SKIP_SLOW=1)

  add_executable(recording_test tests/recording_test.cpp)
  target_link_libraries(recording_test PRIVATE k4core Qt6::Test)
  add_test(NAME recording_test COMMAND recording_test)

  add_executable(ui_test tests/ui_test.cpp src/ui/PanadapterWidget.cpp src/ui/PanadapterWidget.h
    src/ui/SpotDialog.cpp src/ui/SpotDialog.h src/ui/VfoPanel.cpp src/ui/VfoPanel.h)
  target_link_libraries(ui_test PRIVATE k4core Qt6::Widgets Qt6::Test)
  add_test(NAME ui_test COMMAND ui_test)
  set_tests_properties(ui_test PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

  add_executable(window_test tests/window_test.cpp ${NOTIFIER} src/ui/MainWindow.cpp src/ui/MainWindow.h src/ui/FilterPresets.cpp src/ui/DspPanel.cpp src/ui/DspPanel.h src/ui/Diagnostics.cpp src/ui/HistoryView.cpp src/ui/HistoryView.h src/ui/AudioScope.cpp src/ui/AudioScope.h src/ui/Updates.cpp src/ui/Preferences.cpp src/ui/RecordingBrowser.cpp src/ui/RecordingBrowser.h
    src/ui/ActivityPanel.cpp src/ui/ActivityPanel.h src/ui/BeaconPanel.cpp src/ui/BeaconPanel.h src/ui/MapPanel.cpp src/ui/MapPanel.h src/ui/VoicePanel.cpp src/ui/VoicePanel.h src/ui/WorldMap.cpp src/ui/WorldMap.h src/ui/ClearPanel.cpp src/ui/ClearPanel.h src/ui/MemoryPanel.cpp src/ui/MemoryPanel.h src/ui/PileupPanel.cpp src/ui/PileupPanel.h src/ui/MessagePanel.cpp src/ui/MessagePanel.h src/ui/EqualizerPanel.cpp src/ui/EqualizerPanel.h
    src/ui/PanadapterWidget.cpp src/ui/PanadapterWidget.h src/ui/HeardByPanel.cpp src/ui/HeardByPanel.h src/ui/SkimmerPanel.cpp src/ui/SkimmerPanel.h src/ui/DecodedLine.h
    src/ui/SpotDialog.cpp src/ui/SpotDialog.h src/ui/VfoPanel.cpp src/ui/VfoPanel.h)
  target_link_libraries(window_test PRIVATE k4core Qt6::Widgets Qt6::Concurrent Qt6::Test)
  target_compile_definitions(window_test PRIVATE
    PYTHON="${Python3_EXECUTABLE}" K4SIM="${PROJECT_SOURCE_DIR}/tools/k4sim.py")
  add_test(NAME window_test COMMAND window_test)
  add_test(NAME stepsThroughTheBeacons COMMAND window_test stepsThroughTheBeacons)
  set_tests_properties(window_test PROPERTIES TIMEOUT 300 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;SKIP_SLOW=1")
  set_tests_properties(stepsThroughTheBeacons PROPERTIES TIMEOUT 180 ENVIRONMENT QT_QPA_PLATFORM=offscreen)
endif()

# Our own: whisper.cpp 1.9.6 (MIT) with ggml's CPU and Metal parts. Everything else in here is as
# published, but for the lower priority in ggml_graph_compute, marked shK4-IQ in ggml-cpu.c.
if(APPLE)
  enable_language(OBJC)                             # or the .m files are taken for C++
endif()
set(BUILD_SHARED_LIBS OFF)
set(GGML_CCACHE OFF CACHE BOOL "" FORCE)
set(GGML_STATIC OFF CACHE BOOL "" FORCE)
set(GGML_NATIVE OFF CACHE BOOL "" FORCE)            # for every computer, not just this one
set(GGML_OPENMP OFF CACHE BOOL "" FORCE)            # one library less to ship
set(GGML_BLAS OFF CACHE BOOL "" FORCE)
set(GGML_METAL_EMBED_LIBRARY ON CACHE BOOL "" FORCE)
set(GGML_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GGML_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
add_subdirectory(ggml EXCLUDE_FROM_ALL)
add_library(whisper STATIC src/whisper.cpp src/aneforge/whisper-aneforge.cpp)
target_include_directories(whisper PUBLIC include PRIVATE src)
target_compile_definitions(whisper PRIVATE WHISPER_VERSION="1.9.6")
target_compile_features(whisper PRIVATE cxx_std_17)
target_link_libraries(whisper PUBLIC ggml)

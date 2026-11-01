# Native playback (OpenAL-soft): f99_audio. Add with add_subdirectory(audio) before tools/.
find_package(OpenAL CONFIG REQUIRED)
add_library(f99_audio STATIC src/mixer.cpp)
target_include_directories(f99_audio PUBLIC include)
target_link_libraries(f99_audio PUBLIC f99_formats OpenAL::OpenAL)

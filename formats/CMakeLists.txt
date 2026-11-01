# Parsers for original FIFA 99 file formats. Each parser lives in src/<name>.cpp with a
# header in include/f99/formats/<name>.hpp and a spec in docs/formats/<NAME>.md.
add_library(f99_formats STATIC src/placeholder_link.cpp)
target_include_directories(f99_formats PUBLIC include)
target_link_libraries(f99_formats PUBLIC f99_core)

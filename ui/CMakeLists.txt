# Front-end / pause-menu / pop-up screens: resolution, draw commands, interaction, screen graph.
file(GLOB F99_UI_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_ui STATIC ${F99_UI_SOURCES})
target_include_directories(f99_ui PUBLIC include)
target_link_libraries(f99_ui PUBLIC f99_formats f99_core)

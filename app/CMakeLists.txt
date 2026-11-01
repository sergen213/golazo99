# The game executable. Scenes live in a small library so tests can render them too.
add_library(f99_scenes STATIC scenes.cpp match_demo.cpp)
target_include_directories(f99_scenes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(f99_scenes PUBLIC f99_presentation f99_renderer f99_formats f99_core)

add_executable(fifa99 main.cpp)
target_link_libraries(fifa99 PRIVATE f99_scenes f99_renderer_vk f99_config f99_platform f99_formats f99_core)

# Interactive front end (FrontEndModes): f99_ui screens + gameplay, `fifa99 --scene frontend`.
add_library(f99_frontend_app STATIC frontend.cpp)
target_include_directories(f99_frontend_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(f99_frontend_app PUBLIC f99_ui f99_gameplay f99_renderer_vk f99_platform f99_formats f99_core)
target_link_libraries(fifa99 PRIVATE f99_frontend_app)

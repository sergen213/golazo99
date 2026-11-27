# Match presentation: render-only snapshot, cameras, stadium/player/ball/HUD drawing (docs/MATCH_RENDERING.md).
add_library(f99_presentation STATIC src/snapshot.cpp src/model.cpp src/data.cpp src/camera.cpp src/camera_director.cpp src/kits.cpp src/match_scene.cpp src/replay.cpp src/script_cam.cpp)
target_include_directories(f99_presentation PUBLIC include)
target_link_libraries(f99_presentation PUBLIC f99_renderer f99_formats f99_sim PRIVATE f99_core) # f99_sim: exe pose code (skeleton.hpp)

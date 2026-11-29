# SPDX-License-Identifier: GPL-3.0-or-later
# Match presentation: render-only snapshot, cameras, stadium/player/ball/HUD drawing (docs/MATCH_RENDERING.md).
add_library(f99_presentation STATIC src/snapshot.cpp src/model.cpp src/data.cpp src/camera.cpp src/camera_director.cpp src/kits.cpp src/match_scene.cpp src/model_pack.cpp src/model_preview.cpp src/replay.cpp src/script_cam.cpp src/weather.cpp src/normals.cpp src/lighting.cpp src/physics_world.cpp src/weather_physics.cpp src/upscale.cpp)
set_source_files_properties(src/weather.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off) # x87 single-precision ops in the exe's order, no fused multiply-add
target_include_directories(f99_presentation PUBLIC include)
target_link_libraries(f99_presentation PUBLIC f99_renderer f99_formats f99_sim PRIVATE f99_core f99_physics f99_paths) # f99_sim: exe pose code (skeleton.hpp)
# Lighting rigs (docs/LIGHTING.md): the source tree is the last search directory, so a build runs without installing.
target_compile_definitions(f99_presentation PRIVATE F99_LIGHTING_SOURCE_DIR="${PROJECT_SOURCE_DIR}/assets/lighting")

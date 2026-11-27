# SPDX-License-Identifier: GPL-3.0-or-later
# lighting area: lighting rigs (assets/lighting, docs/LIGHTING.md) and smooth normals for the enhanced lit pipeline.
f99_test(test_lighting test_lighting.cpp)
target_link_libraries(test_lighting PRIVATE f99_presentation)
target_compile_definitions(test_lighting PRIVATE F99_TEST_LIGHTING_DIR="${PROJECT_SOURCE_DIR}/assets/lighting")

# SPDX-License-Identifier: GPL-3.0-or-later
# models area: PCMD/CMAP parser and player animation decoder + rig.
f99_test(test_pcmd test_pcmd.cpp)
f99_test(test_anim test_anim.cpp)
# Replaceable models (docs/MODELS.md): glTF/manifest reading, joint guessing, the fit onto the FIFA 99 skeleton.
f99_test(test_model_pack test_model_pack.cpp)
target_link_libraries(test_model_pack PRIVATE f99_presentation)

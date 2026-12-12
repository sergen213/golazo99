# Replaceable models

The referee can be drawn with a custom rigged humanoid model instead of FIFA 99's: one made in a 3D tool
(Blender, Maya, 3ds Max, VRoid, Mixamo, ...) and exported as **glTF 2.0** (`.glb`/`.gltf`), or one taken from another
game. The FIFA 99 animations drive it; the simulation never sees it, so network games may draw different models on each
machine. It works in both presentations.
There is no linesman slot: the [original match draw list](MATCH_RENDERING.md) includes 22 players and one referee.

Choose one on the launcher's **Models** page, in `settings.ini` (`[graphics] referee_model = fifa99 | <pack id>`), or
with `fifa99 --referee <pack id>`. Packages do not include replacement models. The optional
`fifa2001-referee` pack and its four kits require your own files (see below).

## Importing a model

**Models → Import model...** (or `fifa99-launcher --import-model FILE`, which prints the new pack's id) takes:

* a `.glb`, or a `.gltf` with its buffers (embedded or next to it): the launcher writes a pack for it;
* a pack's `model.ini`: the whole pack folder is copied (to install a pack somebody shared).

Packs go to `~/.local/share/fifa99-native/models/<id>/` (Windows: `%LOCALAPPDATA%\fifa99-native\models`); **Remove**
deletes an imported pack. The id comes from the file name.

What "rigged properly" means here:

* one skin (or several sharing the bones) with inverse bind matrices, exported in the rest pose; any rest pose works
  (T-pose, A-pose, arms down): the model is turned and scaled onto FIFA 99's standing pose;
* bones for the hips, the spine, the head, both upper arms, forearms, thighs, shins and feet (a neck is optional); other
  bones (clavicles, hands, fingers, toes, face, hair, twist and helper bones) are fine: they follow the nearest of those
  above them;
* one `JOINTS_0` and `WEIGHTS_0` vector per vertex (the first four influences). Use unsigned byte or short joint
  indices and float or normalized unsigned weights; unskinned meshes parented to a bone (a hat on the
  head) ride that bone; meshes under no bone are left out;
* the model faces +Z with its left at +X and Y up, as glTF requires (Blender's exporter does this);
* each material's base colour texture (any format Qt reads: PNG, JPEG, WebP, ...; KTX2/Basis is not supported) or its
  flat base colour; the texture is multiplied by the base colour factor.

The size does not matter. The launcher guesses the FIFA 99 joint of each bone from its name: Mixamo
(`mixamorig:LeftForeArm` or `mixamorigLeftForeArm`), Blender/Rigify (`forearm.L`, `Ref:DEF-spine.001`), Unreal
(`lowerarm_l`, `spine_01`), 3ds Max
Biped (`Bip01 L Forearm`), VRM/VRoid (`J_Bip_L_LowerArm`) and similar names. It writes its guesses into the pack's
`[joints]` section; when a required joint has no bone, the import names the missing joints and lists the model's bones.
Fix them in `model.ini`. The viewer shows the result in the standing pose: check that the arms and legs bend where they
should.

Only the base colour is used: FIFA 99's lighting decides the shading (normal maps, metalness and emission are ignored).
The renderer skins with three influences per vertex: the three heaviest FIFA 99 joints of each vertex.

## Pack format

A folder holding `model.ini` and the files it names. `;` or `#` at the start of a line, or ` ;` after text, starts a
comment.

```ini
[model]
name = FIFA 2001 referee            ; shown in the launcher
slot = referee                      ; what it replaces: the match referee
source = hbody.rav:torso_legs hbody.rav:torso_leg harms.rav:sleev_short_l ...   ; or: model.glb
textures = skin001.fsh pkshared.fsh face300.fsh   ; .png: one texture named by the file stem; .fsh: every bitmap by its tag
skin = harm hleg hhnd hifa          ; textures with the skin look in the lit renderer
leather = hclt                      ; textures with the boot-leather look (the rest: satin kit cloth)
jersey = hjbx                       ; the texture whose mean colour picks the variant

[joints]                            ; FIFA 99 joint = bone name (glTF node name; .rav bone number)
LowerTorso = 1
UpperTorso = 2
Neck = 3
Head = 4
LUpperArm = 6
...

[variant Yellow]                    ; alternative textures, e.g. kits; any number of variants
textures = ref001.fsh
```

* `source`: the model files in order; `file:mesh` picks meshes of a `.rav` (all meshes without `:mesh`); a glTF file
  always gives all its meshes. Files after the first must use the same bone names, order and parent links.
* Texture names: glTF meshes use `mat<N>` for material N (the importer writes `mat<N>.png`); `.rav` meshes use their FSH
  tags.
* `[joints]`: the FIFA 99 joints are `LowerTorso` (hips), `UpperTorso` (first spine bone above them), `Neck`, `Head`,
  `LUpperArm`, `LLowArm`, `RUpperArm`, `RLowArm`, `LThigh`, `LLowLeg`, `LFoot`, `RThigh`, `RLowLeg`, `RFoot`; L is the
  player's left. Joints not listed are guessed from the bone names; `Joint =` with no bone unmaps one.
  Assign each bone to only one joint. Keep the shoulders and hips apart so the fitting step can tell left from right.
* Variants: in a match the variant whose jersey colour is furthest from both teams' shirt colours is worn (the first
  variant when no `jersey` is given). The launcher's viewer shows any variant.

## How a model is fitted (`presentation/src/model_pack.cpp`)

1. The bind pose is turned onto FIFA 99's standing pose (FSTNDA1 key 0, `roundPose`) by the body axes (shoulders over
   ankles; right shoulder and hip to left), then scaled by the joints' spread around their centre.
2. Each FIFA 99 joint takes its bone's position as its pivot and keeps the stance's axes; the upper arms, thighs and
   shins turn along their bone towards the next joint, the forearms towards their first child bone (the hand). The trunk
   and feet keep the stance's axes: their FIFA 99 axes do not run along the bone.
3. Every vertex is stored in the frames of its three heaviest FIFA 99 joints (each bone counts for its joint, unmapped
   bones for the nearest mapped bone above them, else LowerTorso), so the FIFA 99 skin palette (`exePalette`), including
   the referee's body scale, animates it.
4. Original presentation: the model has no 1998 prelight, so each vertex takes the four-heading `.lm` prelight of the
   nearest, similarly facing vertex of FIFA 99's top-LOD player, both in the stance. The lit renderer lights the
   textures with the model's own normals (computed when a glTF mesh has none).

The FIFA 99 yellow/red card quad and the planar shadows stay as they are.

## The FIFA 2001 referee pack

`tools/models/fifa2001-referee.py <FIFA 2001 disc: zip, CloneCD .img, .iso or extracted folder>` writes
`assets/models/fifa2001-referee/`: eleven files taken unchanged out of the disc's BIG archives (`hbody.rav`, `harms.rav`,
`hhair001.rav`, `hhead300.rav`, `face300.fsh`, `ref001..004.fsh`, `skin001.fsh`, `pkshared.fsh`; ~270 KB) and its
`model.ini`. The model format is in [formats/RAV.md](formats/RAV.md). FIFA 2001 heads only cover the face; the back of
the head is a hair mesh on the face page (`hhair001`, the close cap, bald on face300).

The output is private: do not commit or redistribute it. Developer builds can read `assets/models/`
directly. CMake never installs that directory. For an installed copy, use **Models → Import model…**
on `assets/models/fifa2001-referee/model.ini` or run
`fifa99-launcher --import-model assets/models/fifa2001-referee/model.ini`.
Keep your own packs in the user data directory, not inside a replaceable program version.
Without a pack the referee is FIFA 99's; a pack that fails to load is logged and FIFA 99's referee is drawn.

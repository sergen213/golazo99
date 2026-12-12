# Lighting rigs (enhanced mode)

In enhanced mode the match is drawn by the lit pipeline (`Frame::lighting`, docs/RENDERER.md). Its lights,
ambient, post-processing look and material tweaks come from a **lighting rig**: one INI file per weather and
time of day. Original mode ignores rigs and stays pixel-identical to the 1998 game.

Code: `presentation/include/f99/presentation/lighting.hpp` (parser, `RigSource`), `MatchScene::build`
(`presentation/src/match_scene.cpp`, fills the frame). Tests: `tests/test_lighting.cpp`.

## Files

| Weather (MACH option) | Pitch letter | Day | Night |
|---|---|---|---|
| Clear | C | `clear_day.ini` | `clear_night.ini` |
| Hot | H | `hot_day.ini` | `hot_night.ini` |
| Rain | R | `rain_day.ini` | `rain_night.ini` |
| Sleet | S | `sleet_day.ini` | `sleet_night.ini` |
| Snow | W | `snow_day.ini` | `snow_night.ini` |

The practice ground is always lit as day. The match uses the first `<name>.ini` found in:

1. `$XDG_CONFIG_HOME/fifa99-native/lighting/` (default `~/.config/fifa99-native/lighting/`) — your edits;
2. `$F99_LIGHTING_DIR` when set;
3. `<prefix>/share/fifa99-native/lighting/` next to the installed binary (AppImage, tar.gz, packages);
4. `assets/lighting/` of the source tree (builds run without installing).

To tweak a rig, copy the installed file into the user directory and edit it. **Hot reload:** while a match
runs the game checks once a second whether the file changed (or a user copy appeared or was removed) and
applies it immediately; problems are logged as warnings with line numbers and the bad line is skipped.

A file is applied on top of the built-in rig for its weather and time, so a user file may hold only the keys
it changes (a user file replaces the installed file; they do not stack). The installed files spell out every
built-in value.

## Format

`[section]` headers, `key = value` lines, `#` or `;` comments, case-insensitive keys. Numbers are decimal;
vectors and colours are `x, y, z`; booleans `true`/`false` (also yes/no/on/off/1/0). World positions are FIFA 99
game units (1 unit ≈ 2.4 cm; pitch centre at the origin, +y up, the pitch length along z). Colours are linear
RGB 0..1. Light strength is `intensity` times the colour, on a scale where the sun is about 3.

### `[sun]`

| Key | Meaning | Default (clear day) |
|---|---|---|
| `enabled` | sun on/off (off at night) | `true` |
| `position` | point the sun shines from; only its direction counts for lighting, the shadow-map fallback looks from it | `10800, 23040, 8000` (the original Shadow_init sun) |
| `azimuth`, `elevation` | alternative to `position`, degrees (azimuth from +x towards +z); each keeps the other angle | — |
| `temperature` | colour temperature in Kelvin (used when > 0) | `5600` |
| `color` | RGB colour, used when `temperature = 0` | `1, 1, 1` |
| `intensity` | brightness | `3` |
| `angular_radius` | apparent radius in degrees: shadow softness (0.27 = clear sky, larger = overcast) | `0.27` |
| `shadow` | casts shadows | `true` |

### `[floodlight1]` … `[floodlight16]`

Spot lights (the night rigs define the four floodlights of the original Shadow_init at (±2160, 2400, ±1600)).
A new number adds a light; `enabled = false` switches one off. The sun and the floodlights together are
limited to 16 lights; the first four shadow-casting ones also get shadow maps when RT shadows are unavailable.

| Key | Meaning | Default |
|---|---|---|
| `enabled` | on/off | `true` |
| `position` | lamp position | `0, 0, 0` |
| `aim` | point the cone axis aims at | `0, 0, 0` |
| `temperature` / `color` / `intensity` | as for the sun; `intensity` is the illuminance at 1000 units from the lamp, falling off with distance squared | `5800` / — / `13` (≈ 1 at the centre spot) |
| `cone` | outer half-angle, degrees | `45` |
| `inner` | inner half-angle (full strength inside), degrees | `30` |
| `range` | no light beyond this distance (smooth cut-off) | `9000` |
| `radius` | lamp size: shadow softness | `60` |
| `shadow` | casts shadows | `true` |

### `[ambient]`

The environment: all light that does not come straight from the sun or a floodlight.

| Key | Meaning | Default (clear day) |
|---|---|---|
| `sky` | sky radiance at the zenith | `0.2, 0.27, 0.42` |
| `horizon` | sky radiance at the horizon | `0.52, 0.58, 0.64` |
| `ground` | reflectance of the ground (the pitch's mean colour); what it bounces back is this times the light the sun, the floodlights and the sky give the centre spot | `0.055, 0.11, 0.05` |
| `intensity` | multiplies `sky` and `horizon` | `1` |
| `baked_light_mix` | how much of the 1998 baked vertex colours darkens the stadium textures (0 = none, 1 = full) | `0.35` |
| `gi_intensity` | strength of ray-traced global illumination | `1` |

Radiance is on the lights' scale: a sky of radiance L in every direction lights the ground like a sun of intensity
π × L. Between zenith and horizon the sky follows (1 − height)², so a clear sky (pale and brighter at the horizon)
and an overcast one (brightest overhead) are two colours each. The one environment serves everything:

* it is the sky drawn wherever the picture is empty, with the sun's disc and its glow (a `[sun] angular_radius`
  over about 2° is an overcast sky's bright patch and shows no disc); fog hides it;
* its cosine-weighted mean is the ambient light of every surface, under ambient occlusion;
* glossy materials (roughness under 0.8) mirror it: the sky above the stands, the ground's light below;
* ray-traced GI sees it wherever a ray leaves the neighbourhood: GI rays reach 600 units (about 14 m), what is
  nearer occludes and bounces light, what is farther counts as open environment. The picture is therefore as
  bright with ray tracing as without it; contact shadows and colour bleeding are what GI adds.

Night rigs have an almost black sky; the floodlights' bounce off the pitch is their ambient light. In lit frames
the players' 1998 prelight (`.lm`, that game's lighting baked for four headings) is not applied.

### `[post]`

The look of the picture; the effects themselves are switched in the settings.

| Key | Meaning | Default |
|---|---|---|
| `exposure` | exposure in EV (with auto exposure: the bias over it) | `0.4` on clear and hot days, `0` in rain, sleet and snow, `0.5` at night |
| `auto_exposure_min`, `auto_exposure_max` | auto exposure limits, EV | `-4`, `4` |
| `auto_exposure_speed` | adaptation speed | `1.5` |
| `bloom_intensity`, `bloom_threshold` | glow around bright areas | `0.06` (night `0.08`), `1` |
| `saturation`, `contrast` | colour grading | `1.15`, `1.05` (rain `0.9`, sleet `0.85`, snow `0.9`, each with `1`) |
| `tint` | colour balance multiplier | `1, 1, 1` |
| `vignette`, `film_grain`, `chromatic_aberration` | strengths when enabled in the settings | `0.25`, `0.04`, `0.002` |
| `motion_blur` | shutter fraction when enabled | `0.5` |
| `dof_aperture` | depth-of-field strength in replays and cut-scenes (0 = off; blur grows with narrower camera FOV) | `0.5` |

### `[material.<name>]`

Surface tweaks for every material whose texture and mesh names match the patterns (`*` any run, `?` one
character, case-insensitive). Sections apply in file order; later ones win. Only the keys given change.

| Key | Meaning |
|---|---|
| `texture` | texture tag pattern (FSH tags such as `gras`, `add*`, `glow`, `pola`), default `*` |
| `mesh` | mesh name pattern (stadium node names such as `swdrawl*`, `N_roof*`), default `*` |
| `roughness` | 0 mirror .. 1 matte (default 0.9); under 0.8 the surface also reflects the environment, fully from 0.4 down |
| `specular` | reflectance at normal incidence (default 0.04); under 0.02 the reflection at grazing angles fades with it |
| `emissive` | self-illumination: texture × this is added unlit and feeds bloom (default 0) |
| `lit` | `false` draws the texture without lighting |

Names the match uses besides the stadium data: players use mesh `player` and their kit texture tags (`hifa`,
`harm`, `hulg`, …); the 3D ball (lit matches draw a truncated-icosahedron ball in the B08_90 colours instead of
the 1998 sprite) is texture and mesh `ball` (roughness 0.45, specular 0.05 by default); the enhanced pitch lines are `lines`; goals `net`, corner flags `cflag`, planar shadows `shadow` /
`netshado`. HUD markers, aiming arrows and planar shadow decals are always unlit.

Built-in player looks, which a section may override: skin (`?arm`, `?leg`, `?hdc`, `?hdo`, `?ifa`, `?dfa`)
roughness 0.55, specular 0.028; boots (`?clt`) 0.45 / 0.05; the kit 0.65; gloves and hair keep the defaults.

Built-in material sections: `adboards` (glossier advertising boards), `floodlight_glow` (night: the stadium
`glow` sprites are emissive and unlit), `wet_grass` (rain and sleet: damp grass with a faint sheen, roughness 0.5,
specular 0.004; as the match goes on the rain soaks the pitch towards 0.3 / 0.007, docs/PHYSICS.md).

## What the match fills

* `Frame::lighting`: the rig's sun (directional) and floodlights (spots); `LocalLight::shadowMap` is the index of
  the matching `Frame::shadowLights` entry (the shadow maps are fitted from those lights' positions). The
  environment (`fillEnvironment`): sky and horizon radiance, and the ground's radiance from its reflectance and
  the light at the centre spot.
* `Frame::post`: the rig's `[post]`; during replays and cut-scenes `dofFocus` ± `dofRange` = the view-depth span
  kept sharp: from the nearest to the farthest player / ball in frame (body extent included); the span widens at
  once and narrows with a short glide. Both 0 in live play.
* `Material::{roughness, specular, emissive, lit}`: rig material sections (statics re-styled on reload).
* `DrawItem::prevModel` (players, the ball's shadow caster) and `Frame::prevJoints`: last frame's placement and
  skeleton palette, for motion vectors. `Frame::cameraCut` discards earlier lighting and motion on camera snaps,
  replay switches, seeks or direction changes, rig reloads, jumps over 400 units or 30°, or return from an unlit
  frame. This includes a script changing only the field of view: `Script_execCameraEvent` (0x46312C) checks
  glide duration at event +0x0A (0x46321C). Zero sets the horizontal half-angle (0x663394), start (0x663398)
  and target (0x66339C) together; a glide keeps the current view as its start (0x463559). A camera cut alone
  leaves the ball, cloth and weather simulation intact.
* Mesh normals: angle-weighted smooth normals with a 60° crease angle, welded across UV seams
  (`presentation/normals.hpp`); player skins get them without a crease, stored per influence in joint space
  (`SkinVertex::normal`), so the GPU skinning rotates them with the limbs. The rounded bodies of lit frames
  (`refineSkinnedParts`, docs/MATCH_RENDERING.md) take them in the standing pose over all nodes welded and
  interpolate them inside each triangle; the per-node meshes take them in the PCMD bind pose.

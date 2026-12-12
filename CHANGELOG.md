# Changelog

All notable changes. Versions follow `project(fifa99native VERSION …)` in `CMakeLists.txt`.

## 0.12.4 — 2026-12-12

### Fixed

- **Team Management** no longer stays on “Loading” when opened from the pause menu.
  Substitutions, kick takers, formations, positioning and strategy now use the current match
  squad without overwriting your saved team settings. Bench substitutions take effect at
  the next eligible stoppage.
- **Options** no longer shows a black rectangle around the Match tab during play.

## 0.12.3 — 2026-12-12

### Added

- **Enhanced** mode extends the GPT Image 2 restoration to team selection, Options and
  other front-end and in-match menus. The 65 menu photos have wide and tall versions
  that keep the original composition and colours behind the controls.
- All 13 stadium advertising boards and 17 match HUD graphics, including the clock,
  font, radar and player markers, now have higher-resolution artwork. Team names,
  scores and menu values still come from the game.

The artwork is built in. No new settings or separate download are needed. **Original**
mode is unchanged. You still need your own FIFA 99 files. The artwork is not covered by the GPL.

## 0.12.2 — 2026-12-12

### Fixed

- In **Enhanced** mode, the licensing, Press Any Button and main menu (Match Select)
  backgrounds now fill the selected aspect ratio. GPT Image 2 extended the background edges
  around the unchanged centre artwork. Buttons and click targets stay aligned. **Original**
  mode is unchanged.

## 0.12.1 — 2026-12-12

### Changed

- Select **Enhanced** to use the restored licensing, title and Match Select artwork at any
  resolution. No separate pack or download is needed. Turning off high-resolution menus
  and text no longer disables this artwork. **Original** mode is unchanged.
- Local PNG overrides still take priority. A missing or invalid override now falls back to
  the bundled layer instead of switching the entire screen back to the original artwork.
- You still need your own FIFA 99 game files. The restored artwork is not covered by the GPL.

## 0.12.0 — 2026-12-12

### Added

- Enhanced mode can load a [local HD UI pack](docs/INSTALL.md#enhanced-menu-artwork) for the
  legal notice, title and match selection screens. The 0.12.0 pack shipped separately. Screens with
  missing or invalid required layers keep their usual appearance.

## 0.11.1 — 2026-12-12

### Added

- The Friendly overlay shows both team names and flags as the players walk onto the pitch.

### Fixed

- Teams enter through the stadium's actual opening. Quick Start no longer inherits the previous
  Friendly's stadium. Restart draws a new walk-out shot, and scripted camera zooms now play.

## 0.11.0 — 2026-12-12

The GitHub release provides source and a native Arch Linux / CachyOS x86-64 package.
It uses system libraries. Self-contained bundles remain out of the automatic update channel
pending dependency review. See [Installation](docs/INSTALL.md).

- Select Original or Jolt ball physics independently of graphics. The host negotiates rules,
  physics and compatibility before kickoff; mismatched peers get an explanation. Network
  protocol 6 requires compatible builds on all machines.
- Resolve goal-line crossings after a rebound within the same flight step. Smooth ball
  rotation between physics updates without changing simulation timing.
- Apply fixture deciders, avoid recording incomplete matches, play saved highlights through
  the final frame, and preserve player identities and the scoreboard in new highlights.
- Navigate menus and replay controls with a controller. Releasing a button while paused or
  disconnecting a pad no longer leaves a stale action at kickoff or resume.
- Release match textures when leaving a scene, restore Original materials after graphics
  switches and correct player lighting. Custom models replace the referee, not linesmen.
  Optional game-derived model packs must be supplied locally; they are not bundled.
- Run `fifa99 --self-test results.json` for game diagnostics. The launcher self-test remains
  separate. Native performance and generated frames are reported separately.

## 0.10.0 — 2026-11-28

### Added
- **Replaceable models**: the referee and linesmen can be any rigged humanoid model. Import a glTF 2.0 model
  (`.glb`/`.gltf`, from Blender, Mixamo, VRoid, Unreal or any 3D tool; any rest pose and size) on the launcher's new
  **Models** page or with `fifa99-launcher --import-model FILE`: it becomes a model pack with its textures, and its
  bones are matched to FIFA 99's joints by name (Mixamo, Rigify, Unreal, Biped, VRM naming; editable in the pack's
  `model.ini`). The model is fitted onto FIFA 99's skeleton and the FIFA 99 animations drive it, in both presentations.
  Choose it on the Models page (3D viewer, drag to turn, wheel to zoom), in `settings.ini`
  (`[graphics] referee_model = <pack id>`) or with `fifa99 --referee <pack id>` (docs/MODELS.md).
- The release packages bring one pack: **FIFA 2001's referee** (body, arms, head, its four kits; in a match the kit
  that differs most from both teams' shirts). `tools/models/fifa2001-referee.py` builds it from a FIFA 2001 disc
  image; its `.rav` model format is in docs/formats/RAV.md.

## 0.9.2 — 2026-11-28

### Changed
- Running Setup again (the AppImage on Linux, the setup file on Windows) once Golazo99 is installed now just opens
  the installed launcher instead of the install wizard; it only shows the wizard when nothing is installed.
  `--setup` still opens the wizard (repair, run without installing). **Uninstall…** moved to the launcher's
  **Updates** page (on Windows also Settings → Apps).

## 0.9.1 — 2026-11-28

### Fixed
- Windows: “Update and restart” stayed greyed out. Windows reports the launcher's path the way it was started (the
  shortcuts go through the `current` folder link), so the launcher did not recognise its own installation and
  treated itself like the zip build, which can't update itself. It now finds the installation either way.
  Installs of 0.8.x/0.9.0 need this version installed once by hand with the setup program; updates work from then on.

## 0.9.0 — 2026-11-28

### Fixed
- Gamepads did nothing in the game, whatever the make (DualSense, Xbox, others): the game never started SDL's gamepad
  support, so no controller was ever seen, while the launcher's Controls page (which starts it itself) listed them
  fine. The game now starts it, and controllers already plugged in show up at once.
- Enhanced lit matches: goal nets no longer vanish in snow. The snow cover (and in rain the puddles and ripples) was
  blended after the nets and painted over them wherever the pitch showed through; ground layers and pitch lines now
  draw before the nets, so pitch lines no longer show through the net strands either.
- Network matches no longer jitter. Each tick ran the moment its frame arrived from the network, out of step with the
  picture's interpolation, so on every tick the players stepped back and then jumped ahead, even on a LAN. Now every
  machine runs ticks on its own 30 Hz clock with a small input delay that adapts to the link (2 ticks to start,
  more on a slow or lossy link). When a frame is late, the picture holds on the last tick instead of jumping. In a
  simulated test at 1 ms ± 2 ms, the frames that stepped back or jumped fell from 100 % to 0 %. At 60 ms ± 20 ms with
  2 % loss they fell from 53 % to 0.1 %.
- Internet play is now private per game. Every hosted game gets a new random secret, and the join code carries it
  (it is longer now: `XXXXXX-XXXXXX-XXXXXX-XXXXXX`, with a check symbol that catches typos). The host refuses anyone
  without the current code ("Wrong or expired join code"), so an old or guessed code never opens someone's game.
  Players on the same local network still find and join games without typing anything. Once joined, the game ignores
  packets from any other address. Old 10-symbol codes no longer work.
- A join code now also works from a machine on the host's own network. Most home routers can't send traffic to
  their own public address from inside (no NAT hairpin), so a friend in the same house always got "Error Establishing
  Connection". The joining game now also looks for the code's host on its local network at the same time.
- The Internet host lobby now writes its progress to the log too, and warns when the computer's firewall
  blocks the game port: on Linux it checks ufw and firewalld and names the command to run (for example
  `sudo ufw allow 1106/udp`); on Windows it reminds you to allow the game through Windows Firewall.

## 0.8.1 — 2026-11-28

### Fixed
- Internet play between two machines on the same home network: most routers do not loop their public address back
  into the network (no NAT hairpin), so a join code or public address typed on a machine behind the host's own router
  never reached the host and ended in "Error Establishing Connection". The hosting lobby now also shows the host's
  network address ("Players on this network: join with 192.168.x.y"); type that into the address box instead.

## 0.8.0 — 2026-11-28

### Added
- Windows (64-bit Windows 10 1903 and later, Windows 11): `golazo99-0.8.0-windows-x64-setup.exe` installs the game
  and launcher for your user account without administrator rights (Start menu and optional desktop shortcut, an
  uninstall entry in Settings → Apps), and `golazo99-0.8.0-windows-x64.zip` runs from any folder. Everything the
  Linux version has works there: the launcher pages, game-file detection (CD drives, ISO/ZIP images, Windows
  installations), self-updating with roll back, LAN and Internet play with router mapping and join codes, and the
  perf tools. It is built from the same source tree, cross-compiled from Linux with MinGW-w64.

### Fixed
- A second game could end up on the same UDP port as the first for one address family only, and then never found
  it; a port taken for either family now counts as busy and the second game uses another one.

## 0.7.2 — 2026-11-28

### Fixed
- Hosting still could not map the port on some PCs ("UPnP: no router answered"). Routers answer the UPnP search
  from a different port than it went to, so a firewall on this computer (ufw's default, for one) drops the answer.
  The search now also goes out from the game's own UDP port, which has to be open to host anyway, and the message
  says when a local firewall is the likely cause.
- Menus reacted late: a hover highlight or a key showed up 4 screen refreshes (67 ms at 60 Hz) after the input,
  behind the instant mouse pointer. With vsync the front end queued frames ahead of the screen; it now reads input
  once the last frame is shown (VK_KHR_present_wait), so the change appears on the next refresh (17 ms).

## 0.7.1 — 2026-11-28

### Fixed
- Rain was a wall of streaks that made the game hard to follow. There are now only as many falling drops as the
  ripples on the ground show: drops land at the same rate the ripples ring (about five times fewer drops than
  before in the usual camera).
- Water on players, the ball and the goal frame showed as small squares. Splashes are round water beads with a
  bright rim and a glint that slide down as they fade, and falling drops are tapered with a round head, so slow
  droplets no longer look like dots or squares.
- Hosting an Internet game could not open the port on routers that only speak UPnP IGD version 2. The game now
  searches for IGDv2 connection services too, asks an IGDv2 router for the port with AddAnyPortMapping (and shares
  the port the router picks if ours is taken), reads chunked router answers, and keeps the lease within IGDv2 limits.

## 0.7.0 — 2026-11-28

Enhanced presentation only; the original presentation and network games are unchanged.

### Fixed
- Players (and the whole picture) turned darker with ray tracing on. Ray-traced global illumination looked at the
  dark 1998 stand and crowd textures instead of the sky, and at a ground twice as bright as the real pitch. GI rays
  now cover the surroundings (about 14 m: the pitch, players, boards, the stand beside you) and see the same sky and
  ground as the plain ambient light beyond that, so the picture is as bright with ray tracing as without it; contact
  shadows and colour bleeding are what ray tracing adds.

### Changed
- Lighting that follows daylight instead of two flat colours: every weather has a sky that runs from its zenith
  colour to its horizon colour (clear: deep overhead, pale and bright at the horizon; overcast: brightest overhead),
  and the pitch bounces back the light that actually falls on it, in its own colour. That one environment is the
  ambient light of every surface, the sky you see where the stadium is open (with the sun's disc and glow), what
  glossy things reflect (wet grass, boards, the ball, boots, skin) and what ray-traced GI sees.
- Creases and folds no longer go grey in bright light (multi-bounce ambient occlusion).
- Sunny days are exposed and graded like a broadcast picture (brighter, more saturated grass and kits); floodlights
  are a neutral 5800 K instead of yellowish; rain, sleet and snow keep their muted look with a little more contrast.
- Players are lit by the match's lights alone: the 1998 light map baked into the player models (four fixed light
  directions) is no longer multiplied in, which dulled kits and skin; skin, boots and kits have their own sheen.
- A soaking pitch reflects like a film of water on grass, not like a mirror; rain and snow are lit from above, so
  snow is white by day and bright under the floodlights.
- Lighting rig files (`lighting/*.ini`): `[ambient] horizon` is new and `ground` is now the ground's reflectance.
  A rig of your own from an older version keeps working, but copy the new values if it looks too bright from below.

### Added
- Rounded player bodies in close-ups and all enhanced lit frames: the 1998 meshes are refined into curved surfaces
  (16 triangles per original triangle, smooth normals, welded across the body parts), so shoulders, legs, heads and
  boots lose their facets; shadows and ray tracing use the same shape.
- Sharper player textures: kits, numbers, faces and boots are magnified four times with an edge-directed filter
  (clean diagonals and digits instead of blocky or blurred texels).
- Goal nets that catch things: the ball and every limb of a player push the cloth ahead of them instead of slipping
  through between its knots. A goal bulges the net out over the ball, the bulge goes down the net with the dropping
  ball and comes back with it (live and in replays); a diving keeper or a player sliding into the goal takes the net
  with him, and the net is calm again two seconds later.
- Corner flags on sprung poles: a player running through one or a shot hitting it bends it over, and it swings
  back upright.
- Players are thirteen moving shapes on the animated skeleton for the scene physics (head, chest, hips, arms,
  hands, thighs, shins, feet) instead of one upright capsule: rain splashes along a player lying on the pitch and
  snow melts on him, and arms and legs move nets and flags.
- With Jolt ball physics the ball you see spins as the gameplay ball does: backspin on lofted balls, the spin of a
  curled shot, and the change of spin off a post or the bar.
- Jolt ball physics: the ball can meet several surfaces in one step (off the underside of the bar onto the line,
  post to post, the ground at the foot of a post) instead of only the first one.

## 0.6.5 — 2026-11-28

### Fixed
- Rain and snow cost less CPU per frame: they ran twice on every third frame (the match clock steps 0.03 / 0.04 s,
  the weather step limit was 1/30 s); now once. Frame build time in rain drops about a sixth on average and a quarter
  in the slowest frames.

## 0.6.4 — 2026-11-28

### Fixed
- Rain still left the far part of the pitch dry: ripples came only from drops, which fall within about 60 m of the
  camera. Ripples now ring on all the ground in view, about a third as many as before and fainter.
- Rain sliding sideways while the camera zooms: drops stay put as the rain volume follows the view.
- Goal nets looked transparent close up: the 1998 net texture magnified into faint, blurred strands. Nets now use a
  sharp, higher-resolution copy with crisp, more opaque strands and clear holes.
- Hosting by PCP / NAT-PMP and leaving the lobby at once could leave the router mapping in place for two hours.

## 0.6.3 — 2026-11-28

### Added
- Internet hosting also opens the router port on routers without UPnP: when no UPnP router answers (or it refuses),
  the game asks the router by PCP and then by NAT-PMP (Apple routers, OpenWrt, pfSense, OPNsense, FRITZ!Box and
  others with UPnP switched off). The lobby says which one mapped the port; if the router gave another external
  port, the join code carries that one.

### Fixed
- Rain fell on only part of the pitch in view: drops filled a box over the near part of the view only, so the far
  ground got no splashes, and after the camera pulled back the new ground stayed dry for seconds. The rain (and
  snow) volume now covers all the ground the camera shows, out to about 60 m, keeps the same density as the view
  widens, and fades out at its far edge.

## 0.6.2 — 2026-11-28

### Fixed
- The menu mouse pointer lagged behind the mouse: it was drawn into each rendered frame, so it trailed by the
  frame time plus the frames queued for display (more with vsync or frame generation). The original pointer art
  (front end and in-match screens) is now the system cursor, scaled like the menus, which the desktop moves
  without delay. During play it stays hidden.

## 0.6.1 — 2026-11-28

### Fixed
- Launcher updates: the update check failed with "server replied with status code 403" once GitHub's limit of 60
  API calls an hour for your network was used up (shared by every program on it). The launcher now reads the
  latest release from where github.com's releases/latest page redirects and fetches the assets by their names,
  which has no such limit. Launchers older than 0.6.1 still use the API: if one shows the 403, wait up to an hour
  and check again, or download 0.6.1 from the releases page.

## 0.6.0 — 2026-11-27

### Added
- Graphics settings in the game: the Options screen's Audio/Visual tab (and the pause menu's Options) has four
  Graphics pages (Display, Quality, Lighting, Effects) with every launcher graphics setting, drawn with the game's
  own menu objects. Changes apply at once, also mid-match (presentation, resolution, window mode, vsync, MSAA,
  shadows, upscaling, lighting, effects) and are saved to settings.ini; settings that cannot apply are greyed out.
- Multiplayer lobby: opens on Network instead of the unsupported Modem, and a fourth connection type, Internet,
  joins a host by join code, address or host name. Hosting asks the router for a UDP port mapping (UPnP) and a
  STUN server for the public address, then shows a join code; when the router refuses, the lobby says which
  port to forward instead. Port, address, machine and game names are kept in settings.ini `[network]`, shared
  with the launcher, and `--net-join` accepts join codes.
- The original mouse pointer: the front end's red arrow and the in-match screens' pointer replace the system
  cursor.
- Weather changed in the pause menu's options changes the running match at once (ball surface, rain or snow,
  lighting) and stays after Restart.

### Fixed
- Training: the drill buttons ran the wrong drills (Penalty Shootout started corners, Corners started penalties);
  they now follow the original: Penalty Shootout, Free Kicks, Corners, Training Match.
- Pausing a match pauses its crowd, commentary and effects; they resume where they stopped.

## 0.5.3 — 2026-11-27

### Fixed
- Cut-scenes (walk-out, celebrations, set pieces): the script camera is now interpolated between game ticks like the
  match camera. It used to step at 30 Hz under players drawn at the display rate, so while the camera panned each
  tick's screen motion landed in one frame and the players jittered. Shot changes still cut cleanly.

## 0.5.2 — 2026-11-27

### Fixed
- Enhanced matches: a ball kicked or thrown out of the goalkeeper's hands (or volleyed, headed) spins at a real
  kick's rate (about 8 turns a second) instead of the rolling rate, which at punt speed spun so fast it strobed and
  could look like it was turning backwards.

## 0.5.1 — 2026-11-27

### Fixed
- Enhanced lit matches: goal nets no longer look crunched in the wind. The roof hangs from the back bar instead of
  caving in, and the slack only runs downwards, so the panels no longer crumple into waves between the posts. Goals
  still bulge the net.
- Enhanced matches: the 3D ball spins when the goalkeeper kicks or throws it out (and on volleys and headers);
  before, a ball struck in the air kept its zero spin from the keeper's hands until it bounced.

## 0.5.0 — 2026-11-27

### Added
- Jolt Physics 5.6.0 (MIT, vendored in `third_party/JoltPhysics`, deterministic float math), see
  [docs/PHYSICS.md](docs/PHYSICS.md).
- Optional Jolt ball physics for enhanced matches (`[game] ball_physics = jolt|original`, launcher Graphics page,
  `--ball-physics`; default `jolt`): ground, round posts, crossbar and walls are resolved with Jolt sphere casts and
  a spin-aware contact response, so topspin runs on, backspin bites and post hits deflect by the round normal. The
  air model, nets, goal detection and every event the AI reads stay original; forecasts stay deterministic.
  Original presentation and network games always use the original bit-exact ball.
- Enhanced lit matches: goal nets are soft-body cloth pinned to the frame that bulge on goals and ripple when
  the keeper touches them; corner flags are cloth that blows in a weather-dependent wind; posts and poles cast
  shadows; player capsules push the cloth.
- Enhanced lit matches: rain and snow are 3D particles colliding through Jolt with the ground, goal frame, nets,
  flags, players and ball. Rain splashes, drips off the woodwork and wets the pitch over the match; snow settles
  on the pitch and the woodwork, and players and the ball clear tracks in it.
- `--weather` now also applies to `--scene match`.

### Fixed
- The enhanced 3D ball spun while the goalkeeper carried it; its rotation now comes from a Jolt body that rolls
  on the ground, keeps its spin in flight and holds still in the keeper's hands.

## 0.4.4 — 2026-11-27

### Fixed
- Depth of field in cut-scenes and replays still blurred players, e.g. the celebrating group behind the net after
  a goal (only subjects within ~7 m of one featured object counted, and the in-frame test ignored the horizontal
  field of view). The sharp span now runs from the nearest to the farthest player or ball anywhere in frame;
  only the foreground and the stands blur.
- The automatic replay after a goal kept showing the celebration cut-scene's camera shot instead of following
  the replay: the cut-scene's script camera stayed the view while replaying. It is now set aside for the replay
  and resumes with the gameplay camera afterwards; the fade-out at the replay's end freezes the replay picture.

## 0.4.3 — 2026-11-27

### Fixed
- Depth of field in replays and cut-scenes blurred players standing a few metres in front of or behind the
  featured one (it focused on a single plane). Everyone in frame within ~7 m of the featured player or the ball
  now stays sharp; the in-focus span widens immediately on a subject change instead of gliding, so no subject is
  blurred while focus catches up. Close-up players count by the edge of their body, not their chest.

## 0.4.2 — 2026-11-27

### Fixed
- Building with Clang failed in the Vulkan renderer (frame-generation presenter destroyed while its type was
  still incomplete); GCC accepted it.

### Changed
- Continuous integration runs on the project's Gitea server (Node set up in the Arch job containers,
  `upload-artifact@v3`); the launcher metainfo lists homepage and bug-tracker URLs.

## 0.4.1 — 2026-11-27

### Fixed
- **The game seemed not to start**: with the launcher's Network page left on "Host", Play launched a network
  match that waited, without a window, for a second machine. Play now always opens the game's menus (network
  games are hosted, browsed and joined from Multiplayer there); the Network page has its own
  **Start network match** button for the direct shortcut.
- The launcher window grew wider after Save / Play: the status bar's long messages (command line, log path)
  set its minimum width. They are now cut to the window (full text in the tooltip).

### Added
- Tone mapping **Off** (`tonemapper = off`): the exposed colour, clipped at white, with no curve.

## 0.4.0 — 2026-11-27

### Added
- **Editable lighting rigs** for the enhanced lit pipeline: one INI file per weather and time of day
  (`share/fifa99-native/lighting/*.ini`; copies in `~/.config/fifa99-native/lighting/` win and reload live
  while a match runs). Sun, floodlights, ambient, post-processing look and per-material tweaks; see
  docs/LIGHTING.md. Every match mesh gets smooth normals (players per joint, so they follow the animation).
- **3D ball** in enhanced matches: a lit truncated-icosahedron ball in the original B08_90 navy/white colours
  that rolls with its travel and casts real shadows, replacing the 1998 billboard sprite (Original mode keeps it).
- **Ambient occlusion and contact shadows** in the enhanced lit pipeline: GTAO (default) or SSAO from the
  G-buffer (half resolution above 1440 rows), bilateral-filtered and accumulated over frames, darkening only
  ambient light; short screen-space rays towards the sun (or strongest floodlight) ground players' boots.
- **Ray-traced shadows and global illumination** (enhanced lit pipeline, GPUs with Vulkan ray query): soft
  shadows from the sun or up to four floodlights, sized by each light's radius, and one-bounce diffuse light
  with sky occlusion and colour bleeding from the pitch, temporally and spatially denoised (`rt_shadows`,
  `gi = raytraced`). About 2 ms at 4K on an RX 7900 XTX.
- **Temporal anti-aliasing, AMD FSR 3.1.4 upscaling and frame generation** in the enhanced lit pipeline:
  native TAA with CAS sharpening, FSR quality modes (native AA / quality / balanced / performance) with RCAS,
  and FSR 3.1.4 frame interpolation in windowed play (the UI is drawn on both frames; a presenter thread
  paces the generated and real frames). `--perf-report` lists presented images per frame.
- **Enhanced post-processing** for lit matches: histogram auto exposure that adapts over time, energy-conserving
  bloom, depth of field in replays and cut-scenes (focused on the featured player or the ball), McGuire motion
  blur, AgX / ACES / Reinhard tone mapping, grading (tint, contrast, saturation), vignette, film grain and
  chromatic aberration, each with its settings toggle; **HDR10 output** (ST.2084 swapchain with HDR metadata,
  menus at the paper-white level) on displays that offer it. Rig key `dof_aperture` (default 0.5).

### Changed
- Enhanced matches render through the new lit pipeline: anti-aliasing there is TAA / FSR instead of MSAA
  (MSAA and FXAA still apply to the front end), and stadium textures whose alpha is a cutout are drawn
  alpha-tested so the stands receive AO, ray-traced shadows and bounce light.
- New launcher group "Match lighting and effects (enhanced)" and `--gfx KEY=VALUE` for every new setting;
  ray-tracing options are greyed out on GPUs without Vulkan ray query. Frame generation is off while HDR10
  output is active.

## 0.3.6 — 2026-11-27

### Fixed
- **The referee's card was never in his hand**: bookings showed the card popup but the referee raised an
  empty fist. The card (a flat yellow or red quad on the lower arm, as in the original) now appears while
  the booking animation holds it, live and in replays.

## 0.3.5 — 2026-11-27

### Added
- **Golazo99 Setup** (`golazo99-setup`, what the AppImage now opens): choose your game files (CD or a copy,
  Windows installation, ISO or ZIP; checked as you choose, prefilled from auto-detect) and a destination
  (default `~/.local/share/golazo99`). It installs the program into `versions/<version>/` with a `current`
  symlink, extracts an image's DATA files into `game/` (folders are used in place), points settings at
  the game data and adds an application-menu entry plus an optional desktop shortcut. Running it again
  upgrades or repairs; **Uninstall…** removes only what it created (saves, settings and your original
  files stay). **Run without installing** starts the launcher from the AppImage as before.
  Headless: `golazo99-setup --install SOURCE [--dest DIR] [--no-desktop-shortcut]`, `--uninstall [DIR]`.
- **Installed launcher updates itself**: it downloads the release tar.gz, checks it against `SHA256SUMS`,
  unpacks it into `versions/<new>/`, switches `current` in one rename and restarts. The previous version
  stays: **Roll back to X** on the Updates page.

### Changed
- The AppImage opens Setup; `./…AppImage --launcher` starts the launcher directly (`fifa99` still starts
  the game). A 0.3.4 AppImage that updates itself to this version restarts into Setup; choose
  **Run without installing** there, or install.

## 0.3.4 — 2026-11-27

### Added
- **Launcher updates**: a new **Updates** page checks the latest GitHub release when the launcher starts (and
  on *Check for updates*) and says in the status bar when a newer version exists. In the AppImage,
  *Update and restart* downloads the new AppImage next to the running one, checks it against the release's
  `SHA256SUMS`, replaces the file and restarts the launcher. Other builds get a link to the release.

## 0.3.3 — 2026-11-27

### Fixed
- **Matches started from the front end ignored Enhanced mode**: they used the original LOD switching (players
  popping between models) and the planar per-part shadows instead of the shadow maps. Only `--scene match`
  got the enhanced path.

### Changed (enhanced)
- **Shadow maps follow the camera**: each light's frustum is fitted every frame to the part of the pitch in
  view, so close-ups use the whole map instead of a pitch-wide map; the soft edge is a fixed ~5 cm on the
  ground whatever the fit.
- **Pitch lines**: drawn as 12 cm world-space strips on smooth curves with anti-aliased edges. Lines thinner
  than a pixel fade out evenly instead of breaking up, and lines near the camera are clipped instead of
  dropped (they used to end in mid-pitch).

## 0.3.2 — 2026-11-27

### Fixed
- **Pause screens**: the in-match screens (pause menu, half / full time, replay controls) are drawn over the
  paused match with their translucent black panels, as in the original; they were composited on an opaque
  black backdrop that hid the match.
- **Match rendering (enhanced)**: every player is drawn with the top model and textures. The original's
  640x480 LOD levels (at most 4 full-detail and 8 medium players) made players visibly switch models as the
  camera moved at high resolution. Original presentation keeps the exe's levels.

### Added
- **Menus by keyboard**: Enter confirms the hilited item (like the original's D key) and Esc goes back
  (the back icon) on front-end screens; arrows move the hilite, E jumps to the icon bar.

## 0.3.1 — 2026-11-27

### Fixed
- **Input**: the arrow keys (and d-pad) now move the player in the on-screen direction. The pad word
  carries the camera's d-pad orientation in bits 14-15 like the exe (0x42E660 -> 0x45A448); the port
  always sent 0, which turned every direction by 90 degrees on the Tele camera. The keyboard is the
  exe's device type 1 again, so Z/X/C/V tactics and the new R (1-2 off-ball run) / F (1-2 pass back)
  bindings (`one_two_off_ball`, `one_two_pass_back`) work.
- **Match rendering**: moving players no longer stutter at frame rates above 30 Hz. The render camera
  is now interpolated between ticks like the players; it used to step at 30 Hz, so every tick it pulled
  the interpolated players back on screen. Snaps (reset, mode change) and cut-scene script cameras are
  not interpolated.
- **Match restarts**: corners, goal kicks, throw-ins, free kicks and kick-offs now fade out and back in
  over the players' jump to their places, as in the original. The restart fast-forward (Sim_advance
  0x454ED8) never fired its triggers 0x21 / 0x24, so the fade-cut 0x41BC5C did not run and the players
  jumped on screen. Fades now take 13 presents at 60 Hz (0.22 s), not 13 game ticks (0.43 s), and the sim
  ticks queued during a fade run afterwards, as in the exe. The original has auto replays only after goals.

## 0.3.0 — 2026-11-27

All changes since 0.2.0 (commits 73758b4..f44dfd7).

### Added
- **Commentary**: every sim-side commentary detector is ported and checked against the oracle: keeper save,
  goal, substitution, and the kick, touch and run trees. Also ported: the director lines, the pre-match
  summary and the per-session statics. The commentary director is wired into the simulation (speech duck,
  listener/pan, shouts, intro).
- **Crowd audio**: crowd chants (MIDx 100 Hz sequencer, volume ramps, crowd mode machine, bank selection,
  stereo pairs) and the SND crowd mixer (master level, CRD curves, bend, ambience). Also the action-history
  ring with possession and goal crowd jumps, the exe's random order for crowd, chants and shouts, exact SND
  voice level and pan, and the crowd functions 0x6673A4/0x6673C4.
- **Presentation**:
  - fade cut 0x41BC50, weather particles 0x421F70/0x4221A4, and shadow detail levels 0/1;
  - set-piece aim arrow, player markers, crosshair and off-screen arrows, all hidden in cut-scenes and menus
    under the 0x57BA64 conditions; radar hide conditions 0x417751..0x4177A8;
  - exe trigonometry in the cameras, ball-camera timers, pitch brightness tint, screen-space pitch lines,
    and the exe's tick-clock catch-up;
  - match intro inputs: fixture position 0x65EF3C, setup flags, time of day, derby flag.
  The match goldens were re-baselined against the original captures.
- **Front end**: exact FTEAM, FSTADIUM, LOADGAME and SAVEGAME handlers and the exact FCONTROL device table.
  Lists scroll by pixel, with clip rects and held-button repeat. Added the loading-screen painter 0x4ED560,
  trophy matches end to end, and highlight mode/league fields. The results, charts and team-management rows
  are exact, and the front end runs in lockstep for network play.
- **Network**: match-start barrier (fixes the host's backlog at kick-off). The session is serviced during
  match load. Also added free-port selection, bulk file transfer, network pause, language reload, and
  leaving/out-of-sync notices.
- `f99-asset-explorer`: list directories and BIG/VIV archives, preview FSH textures and FFN font atlases
  (PNG or contact sheet, 24-bit ANSI terminal preview), and compare two versions: install or CD trees,
  a patch over the CD, single files or archives, down to archive members ([docs/TOOLS.md](docs/TOOLS.md)).
- `f99-anim-inspect render` draws stick-figure previews of animation clips, as an animated GIF or a PNG
  contact sheet, optionally overlaying a second clip. `f99-anim-inspect compare` reports joint and
  channel differences between two clips.
- `--perf-report` now also profiles network matches (lockstep latency, queue, stalls), the front end
  (`--scene frontend --perf-report FILE --frames N`), resident memory, per-thread CPU, commentary and replay
  cost; `--tie-break N` sends a `--scene match` draw to extra time and a shoot-out ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)).

### Fixed
- Simulation: Team_lineUp for seed 9 and 8 more exe mismatches found by the human-input oracle and a broad
  oracle sweep. The tick-84107 long-match divergence is gone, and missing or stub speech files no longer
  change the match.
- The first time a chant played, its bank was read from disk on the match thread: up to 450 ms frozen
  from a cold rotating disk. The chant banks are now read ahead in the background at match load.
- Animated front-end screens at 4K (credits) took 23 ms per frame and grew the upscale cache to 1.2 GB:
  now 8 ms and about 0.55 GB, pixel-identical.

### Packaging
- `packaging/release.sh` also passes `F99_ORIGINALS_DIR` and `F99_ORACLE_PYTHON`, so a release build can run
  the original-tree and unicorn oracle tests.

### Documentation
- Status and known-limitation lists updated to match the ported fade cut, weather, shadows, chants,
  front-end results and brackets, and the fixed tick-84107 divergence. Validation runs R1 and R2 were
  re-run. The PCGamingWiki findings are in docs/RESEARCH.md, and the docs explain why there is no
  OpenGL backend and no Flatpak.
- The glibc requirement of the packages is corrected to 2.44 (bundled FFmpeg); 0.2.0 already needed it.

## 0.2.0 — 2026-11-26

The game is playable end to end from the front end, with the original data supplied by the user.

### Added
- **Match simulation**: exact port of the executable's simulation (players, ball, keeper, referee,
  team AI, set pieces, fouls/cards, restarts, both periods, extra time, shoot-outs, training drills);
  the whole `Sim_advance` is byte-identical to the executable under a unicorn differential oracle,
  including human input on one or two controllers per team and the four training drills.
- **Playable match**: front-end kick-off → 30 Hz simulation with live input, rendering and audio,
  pause screens → full time → result into the competition → back to the front end.
- **Front end**: all 148 screens; friendly, Golden Goal, Training, leagues, cups, custom competitions,
  European Dream League; team management, tactics, transfers, player/team editors, user tables,
  default teams, credits, front-end video (FFmpeg `eamad`), music and sound effects; F-key hotkeys.
- **Competition engine** byte-identical to the executable under the emulator oracle.
- **Presentation**: poses evaluated through the executable's skeleton (crossfades, head look, body
  scale), kit-clash handling, referee body scale, camera director with automatic camera modes,
  AISCRIPT cut-scene VM with script camera, auto replay, instant replay screen, highlight save/load.
- **Enhanced presentation**: high-resolution menus and text, MSAA/SSAA (render scale)/FXAA,
  anisotropic filtering, pose-accurate soft shadows, HUD scale and widescreen anchoring, frame
  limiter; original mode gains integer, sharp-bilinear and CRT scaling.
- **Saves**: native versioned save slots, `options.sav` in the original format, user tables,
  highlights; original `game%04d.sav` import/export accepted by the executable's checksum check.
- **Multiplayer**: several local controllers per side; UDP lockstep network play (LAN discovery or
  direct address, IPv4/IPv6) with desync detection; the MLTIPLYR lobby on UDP (browse, host/join, chat,
  `mltset.dat`); the original IPX/serial/modem protocol documented.
- **Launcher**: Network page (host/join, port, machines, teams, sides, name — Play starts the network
  match); Saves page manages the game's real files (`saves/*.f99s`, `options.sav`, `user/`) and converts
  original `USER` saves (`OPTIONS.SAV` through the options loader port, `GAME####.SAV` through the save
  loader port) instead of copying them; `--validate [PATH]` headless validation.
- **Packaging/CI**: CI jobs as scripts runnable locally in `archlinux:latest` (GCC and Clang with
  ASan/UBSan, lavapipe Vulkan tests, clang-format on the formatted files, clang-tidy subset, history-wide
  original-asset scan, packaging validation + artifacts); `packaging/smoke.sh` tests the packages from
  an empty HOME with user-supplied game files (discovery, validation, front end and match renders).
- Docs: TESTING, GAMEPLAY_VALIDATION, COMPATIBILITY, KNOWN_LIMITATIONS.

### Changed
- `fifa99` without `--scene` starts the front end (was the pitch test scene), so the desktop entry,
  the AppImage's `fifa99` mode and the launcher's Play start the game.
- Packages bundle FFmpeg (front-end video) with its licence; PKGBUILD depends on `ffmpeg`.
- Licensed under GPL-3.0-or-later (`LICENSE`): PKGBUILD `license`, AppStream `project_license`, SPDX
  identifiers in the build files and packaging scripts, README and LEGAL.

### Fixed
- Launcher Play started the pitch test scene instead of the game.
- Launcher save import copied original files to a folder the game never reads; backups missed the
  native saves.
- `assets::searchCommonLocations` read a moved-from detection (clang-tidy bugprone-use-after-move).

## 0.1.0 — 2026-10-31

First preview: file-format parsers and tools for every CD format, executable analysis, Vulkan
renderer and SDL3 platform, front-end screens, match presentation demo, game-file discovery and
validation, settings, Qt 6 launcher, AppImage and portable packages.

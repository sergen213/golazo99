# Physics (Jolt)

Golazo99 vendors Jolt Physics 5.6.0 (`third_party/JoltPhysics`, built by `physics/CMakeLists.txt` as target `Jolt`
with cross-platform determinism; `f99::physics::ensureJolt()` registers it once). The original ball simulation never
uses it. Scene physics and gameplay ball physics are separate.

## Weather

Enhanced lit matches (enhanced presentation + lit pipeline) replace the 1998 screen-space rain and snow
(`presentation/src/weather.cpp`, still used unchanged in Original mode and on unlit frames) with 3D particles:
`presentation/src/weather_physics.{hpp,cpp}` (`WeatherPhysics`), drawn by `MatchScene::Impl::drawWeather3d`.
The pitch letter picks the weather: R (rain) and S (sleet) rain, W snow; C and H are dry.

**Time.** Enhanced effects follow `MatchSnapshot::effectsSeconds`: the interpolated 60 Hz simulation frame
counter (`totalSimFrames`, 0x65F1D4) or its recorded value at replay record +0x2EC. Like
`Replay_readInterpolatedFrame` (0x468DB0), playback interpolates the absolute frame numbers by the replay
fraction (0x57F5E4). This is separate from the 100 Hz HUD timer. Pause, a stopped replay, a redraw or a still
rendered eight times (`renderStill`) does not advance the effects.

A seek over 0.25 s or the start of rewind re-seeds the particle volume. Rewind drops future deposits, tracks
and settled flakes, keeping pitch-line caps and growth rates. Continuing backwards moves the seeded particles
and ripples in reverse without creating new collisions or footprints. Wetness and background snow follow match
time. The replay does not record individual impacts, so reverse playback is a visual reconstruction.

**Particles.** Rain and snow fall in a square box covering the ground the view shows out to 2500 units (about
60 m) and the air between it and the eye: the xz bounds of the eye and of the frustum's corner rays where they
meet the pitch. Drops and splashes fade out over the last 30 % of that reach. The box wraps round as the camera
moves; when it grows, shrinks or rises (most frames of a zoom) no drop moves: those outside the new box go, the
rest thin to the box's count, and new ones fill the part the old box did not cover, so all the ground in view is
wet at once. Rain's count is set so its drops land 0.0006 times per square unit per second, the rate the ripples
ring at (`Config::groundRate`: that rate x box area x the time a drop takes to fall the box's height, at most
24000); snow keeps a fixed density (0.004 per square unit, at most 16000). Gravity, air drag towards the wind velocity (terminal fall
7.5 m/s for rain, 1 m/s for snow), a slowly veering, gusting wind, and for snow a per-flake flutter. Collision:
one broad-phase query (`CollectTransformedShapes`) per step gathers the bodies of `PhysicsWorld` overlapping the
volume (posts, crossbars, cloth nets, flags, player limbs, ball; the ground is the plane y = 0, the ground body is
skipped) and marks the 64-unit squares of the ground within a step's travel of one; each particle below the highest
of those bodies and over a marked square then ray-casts only the bodies whose bounds its step segment touches.
Forward particle steps are at most 1/20 s.
The body's `Surface` user data decides what a hit does:

- Rain: a small burst where a drop hits a body, and two short-lived droplets (crown on the grass, bounce off bar and
  players); hits on posts, crossbar and net queue a drip that falls from
  under the frame a moment later. The pitch darkens and its highlight sharpens with wetness
  (`1 - exp(-t / 150 s)`; roughness towards 0.3, albedo down to 72 %), and from about a quarter wet standing water
  (a fixed puddle mask, more in the goal mouths and the centre) shows as a dark, glossy layer. Falling drops are
  drawn as tapered drops along their motion (a round head with a glint, at least four times as long as wide, so a
  slow droplet is never a dot) and bursts on bodies as round beads with a bright rim that slide down as they fade.
  Ground ripples are not the drops' hits (the drop volume stops where drops get too small to see): rings spread at
  0.0006 per square unit per second anywhere on the ground in view (the frustum's footprint on the pitch and its
  surround, `setRippleArea`), already ringing at every age on the first frame.
- Snow: flakes landing on the ground add to the cover map; on top surfaces (normal up) of the goal frame, flag
  poles and nets they settle and stay; snow on a net falls off while and two seconds after the ball or a limb pushes
  it (`PhysicsWorld::shaking`), snow on a knocked flag pole while it swings, and none stays on the flags, which
  never stop moving in the wind. Players and the ball melt what lands on them.

**Snow cover.** A 384 x 512 map over the pitch plus a 700-unit border (the surround), fading out over its last 40 texels: per texel, cover = rate x (t - last
cleared) + landed flakes, with the rate varied by low-frequency noise (drifts) and the result shown in patches
while thin. Player feet (radius 9 units) and the ball on the ground (6) stamp tracks each time step; the lines are
capped at 35 % cover so they stay readable. The map is uploaded at most every 0.15 s of game time through
`Renderer::updateTexture` (waits for in-flight frames sampling it) and drawn as one alpha-blended, lit, shadow
receiving quad over the pitch.

**Cost.** About 6000 particles x a handful of AABB tests plus a few dozen narrow-phase ray casts per step; the
snow map is rebuilt (200 k texels) at most about seven times a second.

**Limits.** Splashes and settled flakes are billboards in `WorldBatch` (no instancing); settled snow on a pushed
net or a swinging flag pole is not carried with it, the whole body's snow is shaken off instead; flakes on a net
swaying in the wind stay where they landed; stadium roofs and stands are not in the physics world, so
nothing settles there.

## Gameplay ball

Choose `[game] ball_physics = jolt|original` in settings.ini (default `jolt`) or override it with
`fifa99 --ball-physics jolt|original`. Ball physics is independent of graphics in every mode: either presentation
can use either physics profile. In network games both peers use the host's choice from the match recipe and
validate it with a goalpost collision probe at kickoff. Replays and highlights play recorded snapshots and
never re-simulate.

**What changes.** `Ball_collideStep` (`simulation/src/ball.cpp`) keeps the exe's air model (drag 0xEB, Magnus from
`tspin`, gravity 0x2F5C), so the kick solvers in `flight.cpp` still hit their targets, and keeps the exe's net
surfaces, net contact, goal-line crossing and `Ball_markGoal`, so goals, restarts and commentary work unchanged. The
ground, posts, crossbars, stand walls (0x41DF38) and fun-mode walls become Jolt contacts (`simulation/src/ball_jolt.cpp`):

- The step's motion of the ball sphere is cast against static shapes: a ground box, round posts and crossbars
  (`CylinderShape`, at the exe's frame geometry), the slanted stand walls and, with fun mode 1, the side walls and
  the end walls beside and above each goal mouth. The gates are the exe's (ground below y = 0, the frame only near a
  goal line and not while a net holds the ball, stand walls outside the pitch, fun walls on). The earliest contact
  the ball moves into wins; a net surface the exe's routines find earlier still wins over it.
- Response, in 16.16 fixed point: a hollow sphere (I = 2/3 m r^2) with restitution and Coulomb friction at the
  contact point, so slip turns into spin and spin into tangential speed. Ground: the surface's restitution, friction
  1 - bounceRetain (the exe's tables per pitch); posts and bar: 0.5 restitution (the exe's halving), friction 0.25;
  stand walls 0.6, fun walls 0.75. The rest of the step continues along the new velocity.
- Each rebound starts a new sweep over the time left in that 1/60 s frame. The nearest solid and both sets
  of net surfaces compete again. A goal counts only if the whole ball crosses the line between the posts and
  under the bar **before** that contact. The crossing does not stop the ball. A rebound can score on that
  same frame; hitting the net later cannot turn a miss into a goal or award a second goal. Each contact sets
  its own flags, stamps and events; the bounce list gets one entry per frame. A ball below the pitch after
  net contact bounces where it is.
- On the ground the ball skids with sliding friction (friction x g per frame) until its contact point stops
  slipping, then rolls with the exe's rolling decay and stop threshold: topspin runs on after a bounce, backspin
  bites. Ground passes start rolling, so their roll distance matches the exe's solver.
- `BallState` carries the angular velocity (radians per sim frame, 16.16): `tomega` for the integrator,
  `omegaRing[]` per forecast entry and `omega` at the played frame (all zero with the exe's physics). Kicks start
  rolling (ground) or with light backspin (lofted), plus the kick's curve spin about the vertical
  (`tspin x kSpinToOmega`). In the air the spin decays like `tspin` (0xF9DB per frame), and the vertical part stays the
  Magnus parameter: a post or bar hit that changes it changes the curve. The dribbled ball rolls with its steering
  velocity; a carried ball (off the ground) does not turn.

Every event the rest of the simulation reads is still produced: bounce 0x40 with the first-bounce landing and the
bounce list, post 0x1000 / bar 0x2000 with stamp 8 and the PostHit / BarHit events, fun wall 0x8000, stand wall
stamp 7, rolling 0x04000000, out of pitch 0x10, area flags, apex/height markers, the rest bit and the net flags.

**Determinism.** Lockstep, replays and the AI's forecast ring need a step to depend on `BallState`/`World` alone, so
there is no `PhysicsSystem` (warm starting, contact caches, sleeping and job threads keep state between steps):
contacts are stateless shape casts against immutable shapes cached per goal-frame geometry, with Jolt built
`CROSS_PLATFORM_DETERMINISTIC` and `ball_jolt.cpp` compiled without FP contraction; the response is integer math.
`tests/test_ball_jolt.cpp` checks that a shot integrates identically after unrelated shots and on another thread,
that shots either side of a post's centre glance off to that side with the post flag, that the bar is hit, that a
goal still scores through the net routines, that the angle of post and bar, the foot of a post and a fun-mode wall
at ground level each give both surfaces' flags in one step with the ball leaving away from both, that no step of
those adds energy beyond gravity's or ends below the ground, that a ball rolled into the foot of a post turns away
with the post event, that a ground pass comes to rest with rolling spin, that a curled shot's vertical spin has the
sign of its bend, that topspin skids further than backspin, and that two full matches with Jolt physics reach full time with equal state hashes.

**Timing and tests.** `Ball_integrateTrajectory` (0x4761A4) still applies forces and advances the forecast once
per 60 Hz ball frame. `test_ball_jolt` compares a second of free flight with Original, checks the first impact
on turf, post and crossbar against the geometric distance (within 1/16 unit) with 1, 2 and 4 equal sweep segments
per frame, and compares position, flags and angular velocity during playback with a full 180-frame forecast.
The 120 and 240 Hz experiments subdivide linear travel only. They are not alternate gameplay rates: replaying
drag, gravity, spin decay or net springs at every subdivision would change kick distances and timing.

**Limits.** After four solid impulses in a frame, a final sweep still checks the line and net and stops at
any fifth solid rather than passing through it. Further response waits for the next frame. The posts and bar
keep the exe's 6-unit thickness and the nets keep its flat-surface behaviour (cloth nets are presentation only).

## Scene physics

Enhanced lit matches (enhanced presentation with the lit pipeline) run a presentation-only Jolt world,
`presentation/src/physics_world.{hpp,cpp}` (`PhysicsWorld`, metres inside, `kMetresPerUnit = 2.44 / 152`). It never
feeds back into the simulation; original mode never creates it. `MatchScene` creates it on the first lit frame.

**Time.** The same fractional clock as weather drives the scene, not `build()` calls. Only creation and seeks
over 0.25 s reset it to rest (cloth at its rest shape, flag poles upright, ball orientation identity) and settle
it for 90 fixed 60 Hz substeps. Changing the camera does not reset a moving net. On continuous rewind the
recorded targets run backwards while the solver uses positive time steps. This reconstructs contact with the
net rather than attempting to reverse the solver. Wind gusts take their phase from snapshot time.

**Layers.** `kStatic` (posts, crossbars), `kMoving` (player limbs from the hips up), `kLegs` (thighs, shins, feet),
`kGround` (the pitch box, top at y = 0), `kBall`, `kFlag` (corner flag poles and cloth), `kNet` (goal net cloth). The
ball never touches the ground body (its height is the simulation's and it rolls by rule), `kLegs` nor `kNet` (the
nets take the ball's push face by face, below); `kFlag` meets only limbs, legs and the ball.

**Ball.** A 6-unit dynamic sphere (the enhanced ball's drawn size) whose linear velocity is set each step towards the
snapshot position (`trackBall`; jumps over 200 units or a reset teleport it, keeping the orientation). On the ground it
rolls without slipping (w = up x v / r); in flight it keeps its spin (light angular damping); contacts with posts,
crossbars and the players' heads, bodies and arms change it; their legs do not (a dribbled ball keeps its roll). A strike in the air (goal kick, punt or throw out of the keeper's
hands, volley, header: the imposed velocity jumps by more than 3 m/s beyond gravity from rest or turns by more than
20°) gives it a forward roll in its direction, capped at 50 rad/s (about a real kick's 8 rev/s; the no-slip rate of
a punt would strobe at 60 Hz). The 3D ball draws the body's rotation at the snapshot position.
With Jolt gameplay ball physics the simulation has the ball's real angular velocity: `snapshotOf` puts
`BallState::omega` into `BallView::spin` (rad/s, the same axes and handedness as the scene; `BallView::spun` says it
is there), and `trackBall` then sets exactly that on a free ball each step instead of the rules above, scaled by 5/6
(the simulation's ball radius over the drawn one, so a rolling ball's skin keeps pace with the ground) and in the air
limited to 50 rad/s with its axis kept: ground passes roll and skid, lofted balls carry their backspin, curled shots
turn about the vertical the way they bend, and a post or the bar changes the spin as the simulation computed it. With
the exe's physics and in replays and highlights (they play the exe's 0x2F4-byte records, which
have no room for a spin) `spun` is false and the rules apply.
While a goalkeeper holds it (`BallView::held`) the body is kinematic and keeps its orientation in the keeper's yaw
frame: no spin while he carries it or winds up a throw or kick. `held` comes from the simulation (possessor in slot 0 in
State201 0x539280, or holding it off the ground); replays have no possession field, so `snapshotOfRecord` derives it
from a ball 12..110 units up within 30 units of a goalkeeper (record format unchanged).

**Goal nets.** One soft body per goal over net.pc's profile (roof, back through the mid corner, both sides; dimensions
read from the model), about 12 units between vertices (Jolt collides cloth vertices, so the spacing stays under the
ball's diameter), vertices on the crossbar, the back bar (the roof's back edge, where real nets hang from the
stanchions), posts and ground pinned. Edges get 3 % slack along the vertical only, so the back and sides hang loose
without slack across the mouth or the depth crumpling the panels; soft edges (compliance 1e-2) let it stretch. Posts and
crossbar are static cylinders (`Surface::Post` / `Crossbar`).

**Cloth against the ball and limbs.** Jolt collides a cloth's vertices only, 12..24 units apart, so the ball and limbs
would slip through between them. After every substep `PhysicsWorld::pushCloth` therefore treats the ball as a sphere
and each limb as a row of spheres a radius apart, sweeps each along its path of the substep in half-radius steps and
moves every face a sphere touches out of its way (the face's unpinned corners, by their share of the touched point).
The ball's sphere runs on the simulation's path (`trackBall`'s targets), not on the Jolt ball body's, and the ball's
body does not collide with the nets (`layers::kNet`), so nothing holds it back. Edges stretched by a push would pull
a face back through the sphere within one step, so on a net the corners of a pushed face are held where the push
left them through the next step (their inverse mass is zero for it), and a face that was held is brought back to a
sphere that has moved up to 10 units away from it, as long as that takes it nearer its rest place and until it is
within 3 units of it: the net rests on a limb or the ball and comes back with it, and is not dragged along by one
that slides over it. A flag only takes the push and the pusher's speed (it is too light to pull itself through
anything). A face that would end more than 70 units from its rest place lets a limb go instead (a player walking
through a net from behind passes through). For two seconds after its last push a cloth has five times its linear
damping, so it is calm again instead of swinging for several seconds. None of this acts on a cloth nothing touches:
the nets hang and sway exactly as without it. The face tests run per group (the ball, each player within 150 units
of a cloth) over the faces inside the group's bounds only.

**The ball in a net's pocket.** The simulation's own net is a flat spring: it lets a 25 m/s shot about 60 units past
the drawn net within six frames and brings it back slowly, and the ball drops meanwhile. Faces pushed by the ball's
sphere alone made a spike with the ball at its tip, and a ball dropping outside the net took them down with it like
a sock. So once the ball has gone out through a net's rest surface (`Cloth::pierced`: its path of the substep
crosses a rest face, and the surface is between the goal's inside and the ball) the net bulges as a whole instead:
every unpinned vertex is at least a smooth bump's height beyond its rest place and held there like a pushed face,
and the ball's own sphere does not push that net meanwhile. The bump is as high as the ball's far side plus 2
units, flat for 18 units around its foot (the ball and a cell of the net: the faces between the vertices are flat)
and falls from there as a raised cosine over 1.25 times its height (at least 40 units, so the cloth stretches by
less than half). Its foot is where the ball is nearest the rest surface and it points from there to the ball,
leaning as far as it takes for the panels around a corner from the foot to clear the ball as well (the side net,
which a ball in the back net beside it would otherwise stand through). It moves along the net with the ball,
shrinks as the ball comes back and ends when the ball crosses the surface again; further than 160 units from the
surface (more than the simulation ever takes a ball into a net) there is none. The state follows the ball's
positions alone, so it is the same live and in replays, played
forwards or backwards: a move of up to 120 units in a substep is a path (a tick's, also over a cut or a reset, which
leave the state alone), a longer one is the ball put somewhere, with no pocket until it goes through a net again. A
ball that comes in through a net from outside (`Cloth::dented`: a shot against the side netting) only pushes the
faces and is in no pocket when it leaves; one that goes around the frame (over the bar, wide of a post) never
crosses the surface.

**Corner flags.** The pole (`Surface::FlagPole`) is a 0.3 kg dynamic capsule on a sprung foot: a swing-twist
constraint to the world at the foot (no twist, 70 degrees of lean any way) whose swing motor holds it upright at
3 Hz with damping 0.5. Limbs and the ball knock it over; it swings back and is at rest again about 0.6 s after
they let go, then sleeps until the next knock (gravity does not act on it, so its rest is exactly upright).
`PhysicsWorld::flagPole` gives its rotation about the foot; after every substep the flag cloth's pinned column is
moved onto the pole, and `MatchScene` draws the cflag.pc pole parts with that transform (`LitRole::Pole`, last
frame's for motion vectors). Flag cloth (cflag.pc's extent) in a gusting wind: 2.5 m/s, 5.5 with rain, 3.5 with
snow; quadratic face drag, nets at 0.3 of the flags' scale.

**Players.** Thirteen kinematic capsules per visible player and official follow the animated skeleton: head, chest,
hips, upper arms, forearms with the hands, thighs, shins, feet (`Limb`; radii 3..9.5 units). `drawPlayer` takes each
capsule's axis from the frame's pose palette (rig joint and two points in its frame, measured on the top model) and
`stepPhysics` hands them to `PhysicsWorld::trackPlayer`, which moves the bodies there over the step (`MoveKinematic`,
the axis turning by the shortest arc). A capsule gets its length when its player shows up; hidden players park
6000 units below the pitch; showing up, a reset and a jump of more than 100 units teleport without a velocity. Rain
and snow hit every limb (`Surface::Player`). Every limb pushes the cloth (see above): a diving keeper or a player
sliding into the goal carries the net with him.

**Rendering.** Cloth goes through the skinning path, one joint per vertex (translation to it, rotation of +y onto its
normal) in chunks of up to 256 vertices (skin joint indices are bytes): shadow maps, RT shadows and motion vectors as
for the players, no renderer change. In lit frames the static net.pc / cflag.pc cloth parts are replaced by the cloth,
the posts and the leaning poles cast shadows, and with shadow maps the planar net and flag shadow decals are dropped. The net uses
an 8x copy of the 1998 texture (tiled per panel, alpha blended) with the strands cut out of its interpolated alpha:
clear holes, crisp strands at 70 % alpha (the original's 2-texel strands at alpha ~0.4 magnified into faint, blurred
bands near the camera, so a close net looked transparent). Only the strands cast; flags are opaque.

**Tests.** `test_scene_physics`: pinned frames stay put, nets hang behind the goal line and sag, the flag drops, a
rolling ball turns at v / r, a held ball has zero angular velocity and turns only with the keeper, a ball given the
simulation's spin turns by it (capped in the air, not when held), a 25 m/s shot that goes 60 units into the back net
and one 24 units into the roof have the net bulge over them (64 and 28 units along the shot) with cloth ahead of the
ball's centre and none inside the ball all the way in and out, the net calm two seconds later and a reset hanging it
bit for bit as before, a ball that drops 36 units in the pocket keeps the cloth ahead of it and pulls no part of the
net down by more than 5 units (pushed faces followed it all 36), a ball against the outside of the back net and one
over the bar get no pocket, a cut while the ball is in a pocket leaves it there and the net does not come after the
ball once it is back inside, a lying player takes the side panel with his head all the way where an upright one at
the same feet leaves it untouched, a ball through a player's shins keeps
its spin while his chest changes it, a player running through a corner flag and a shot hitting it lean the pole to
its 70-degree stop, it is upright and still 1.5 s later with the flag's pinned column on the pole throughout, and a
reset reproduces the settled state (the flag bit for bit). `test_weather_physics` checks that
rain splashes along a lying player, that snow melts on him, and that snow stays on a quiet net and falls off when a
shot goes in.

**Limits.** The pocket is a shape, not a simulation of the net: a bump of one profile, as smooth on a hard shot as on
a soft one. Vertices on the frame do not move, so right by a post, the bar or the ground the net cannot go over a
ball the simulation has outside the frame (a ball dropped to the ground 60 units behind the back net's foot ends 23
units outside it). A ball put beyond a net (a replay that starts, or is jumped to, with the ball in the pocket) is
in no pocket and shows outside the net until it is back inside; a replay jumped to the moment a shot against the
outside of a net has pushed it in takes that ball for one inside the goal, and the net follows it out when it
leaves. The limbs' faces are pushed one after another, not solved together, so a diving player's head has the side
panel standing up to 18 units off it. Near the ground a net follows a ball rolling back out by a few units before it
lets go. Without shadow maps the planar flag shadow decal stays upright while
the pole leans (as it stays still under the moving cloth). The alpha-blended net
writes no motion vectors (as the static net before). Replays and highlights show the rule-based spin
even of a match played with Jolt ball physics.

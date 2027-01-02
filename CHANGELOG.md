# Changelog

What changed for people who use Suevite. Each version has a **Breaking** part when something needs work on your side
([what may break, and when](Docs/Stability.md)). Git holds the full history.

## 0.2.0

In development.

**Breaking**

- **The editor's automation server wants an access token first.** `scripts/mcp_editor.py` sends it by itself: use the new
  version of the script. A client that connects to the port itself must send `{"auth":"<token>"}` before anything else;
  [MCP.md](Docs/MCP.md) says where the token is. `suevite mcp` and the rest of the CLI are not affected.
- **Multiplayer clients are always in the host's scene.** A client that joins from another scene now loads the host's, where it
  used to stay in its own; and a client that reconnects keeps its peer ID instead of getting a new one (set the project's
  `Network.ReconnectSeconds` to 0 for the old behavior). Builds of 0.1 and 0.2 cannot play together.
- **Networked entities that a client's script destroys come back** after a second, unless the host destroyed them, too: they
  used to stay gone on that client. Destroy them on the host, or hide them on the client instead
  ([Networking.md](Docs/Networking.md)).

**New and fixed**

- **Multiplayer scene changes:** `Scene.Load` on the host takes every client along, and the new `PeerReady` event says when each
  has arrived ([Networking.md](Docs/Networking.md#changing-scenes)).
- **Reconnecting:** a client whose connection ended comes back as the same peer and owns what it did, also after a crash
  with `Network.GetReconnectToken()` ([Networking.md](Docs/Networking.md#coming-back)).
- **Smooth corrections:** a predicted character that the host corrects glides to the right place (`Network.CorrectionSmoothing`,
  0.1 seconds) instead of jumping there. Its owner keeps to `Networked.MaxInputSpeed` by itself, and hears of a new scale
  ([Networking.md](Docs/Networking.md#prediction)).
- **Custom shaders:** materials can have their own GLSL surface code (a `.bshader` file), with parameters the Material Editor
  shows, textures, unlit and custom lighting, and errors with file and line in `project.validate`
  ([CustomShaders.md](Docs/CustomShaders.md)). Entities override parameters through `Material.Parameters`.
- **Fog:** a `Fog` component adds height fog, lit by the sun, over surfaces, the sky and particles. With `Volumetric`, shadows
  cut shafts into it and point and spot lights glow ([Rendering.md](Docs/Rendering.md#fog)). The graphics setting
  `VolumetricFogQuality` lowers its cost or turns it off.
- **Baked indirect light:** an `IrradianceVolume` lights the inside of its box with what comes through windows and off walls,
  instead of the sky's even light. Bake with the inspector's button or `lighting.bake`, again after changing lights or the level
  ([Rendering.md](Docs/Rendering.md#baked-indirect-light)).
- **Reflection probes:** inside the box of a `ReflectionProbe`, shiny surfaces reflect a picture of the room in the right place
  instead of the sky. `lighting.bake` takes the pictures ([Rendering.md](Docs/Rendering.md#reflection-probes)).
- **Screen-space reflections:** with `PostProcess.SSREnabled`, smooth surfaces reflect what is on the screen, moving things too
  ([Rendering.md](Docs/Rendering.md#screen-space-reflections)). The graphics setting `SSRQuality` lowers their cost or turns
  them off.
- **Decals:** a `Decal` projects a picture onto the surfaces in its box: marks, dirt, cracks and signs that change color, normals,
  roughness and metallic, or glow. `Mesh.ReceiveDecals` says which meshes show them
  ([Rendering.md](Docs/Rendering.md#decals)). `Scene.AddDecal` leaves one where something hit, fades it out and keeps to a limit.
- **Navigation:** a `NavAgent` finds its way around walls and other agents, with or without a `CharacterController`, on a `NavMesh`
  baked from the level's static colliders with the inspector's button, `navigation.bake`, or from Lua for levels that scripts
  build. Lua can also ask for paths, the nearest ground and random places ([Navigation.md](Docs/Navigation.md)).
- **IK joint limits for arms and legs:** `SwingAngle`, `TwistMin`, `TwistMax` and `JointLimits` now hold `TwoBone` chains too, and an
  entry for the chain's own joint bounds its target rotation. The scene view draws the limits of the selected entity.
- **Skeleton pictures** in the Animation Mask and Joint Map windows: joints colored by weight, and both rigs side by side at rest
  or playing a retargeted clip.
- **Spring chains collide with whole bones** (`WholeBones`), so a railing or a pole no longer slips between two joints. The
  edit preview also collides with kinematic bodies that nothing moves.
- **Balancing ragdolls step:** with `Ragdoll.StepDistance` and `Foot` on two bones, a pushed character puts its feet back under itself
  (`IsRagdollStepping`). `Kinematic` on a bone lets more joints than the root follow the animation.
- **Agents can do what the editor's buttons do:** `play.start {"simulate": true}`, `play.pause`, `play.resume`,
  `render.debug_view`, `asset.create_folder`, `asset.delete_folder` and `editor.clear_thumbnails`.
- **The `suevite` CLI renders:** `render.screenshot`, `render.compare` and `render.stats` work without the editor or a
  window, game UI included, on any machine with a Vulkan 1.3 GPU (or a software one). `--gpu` picks the GPU.
- **MCP clients see pictures:** screenshots, comparisons and previews come back as images, not only as file paths.
- `UI.MeasureText` in headless runs measures the built-in font that games are drawn with.
- **Sounds are limited to `MaxVoices`** (a project setting, 64 by default). Beyond it the lowest `AudioSource.Priority`, then
  the quietest, fall silent; sources keep their place and come back. `Audio.GetStats()` and `audio.stats` report it.
- **A limiter after the Master bus** keeps loud mixes from distorting. It delays audio by 2 ms.
- **`AudioSource.Occlusion`** lowers and muffles a sound while something solid is between it and the listener.
- **`Time.SetScale`** pauses the game from Lua while its menus go on, and slows it down or speeds it up.
- **`Animator.HiddenNodes`** hides parts of an animated model, such as the weapons a character does not hold.
- **A new sample, Emberfall:** a third-person dungeon adventure in four levels with real art, characters, music, saved
  games, three difficulties and a boss at the end ([Samples/Emberfall](Samples/Emberfall/README.md)).
- **A new sample, Skyroll:** a rolling ball race on curved tracks in the sky, with nine levels in three worlds, moving obstacles, stars
  and balls to buy ([Samples/Skyroll](Samples/Skyroll/README.md)).
- **Ogg Vorbis and Opus clips play**, streamed or not, in projects and exported games.
- A damaged or crafted `.wav` (RF64, Wave64) that claims an impossible length no longer writes past its buffer when it loads.
- A script whose `xpcall` message handler never returns no longer hangs the editor or the CLI.
- `play.step` steps a paused game and leaves it paused; before, it reported success without running a frame.
- Deleting a folder in the content browser is refused during Play and Simulate, as for a file, and the editor now shows a
  warning when a deleted file or folder was or held the project's start scene or icon.
- **`InterpolatePhysics`** (a project setting, off by default) shows bodies and characters between physics steps, so they move
  smoothly at any frame rate without a faster physics step ([how to follow them](Docs/ScriptingAPI.md#smooth-motion-at-any-frame-rate)).
- **Large levels run faster:** entities and physics bodies that stand still cost much less per frame, shadowed lights and
  textures cost less to prepare for drawing, and destroying thousands of entities at once no longer freezes the game.
- **Scenes with more than 256 lights keep the right ones:** the lights that matter most to the camera's view are drawn, and those
  out of view no longer take their place. Before, lights past the limit were dropped in scene order.
- **Meshes and textures share GPU memory** instead of taking a driver allocation each, which some drivers limit to 4,096.
- **Occlusion culling:** meshes, lights and shadows hidden behind walls are no longer drawn, without baking or setup and without
  changing the picture. Indoor levels run much faster. It is on by default; `OcclusionCulling` in the project's graphics
  settings or Lua's `Graphics` turns it off ([Rendering.md](Docs/Rendering.md#occlusion-culling)).
- **A GPU memory budget:** past it, meshes and textures not used lately are removed and uploaded again when needed. It follows
  the driver; the graphics setting `GpuMemoryBudget` sets it in MiB. `memory.stats` reports use, budget and evictions.
- **`Scene.Load` frees memory:** assets that only the previous scene used are released about a second after the switch. Before,
  everything a game had loaded stayed until it closed.
- **Script errors show one clear call stack:** what was running comes with the message, coroutines show who started them, modules
  have short project paths, and tables raised as errors show their `__tostring`. Errors in metamethods and endless loops that a
  script caught have a call stack too. `scriptError` events carry it apart from the message, in `traceback`.
- **A script profiler:** `script.profile` and the statistics overlay show which script callbacks take the time, and Tracy builds
  show each call as a zone ([how to use it](Docs/ScriptingAPI.md#finding-slow-scripts)).
- **A Lua debugger in the editor:** breakpoints (with conditions, hit counts and log messages), stepping, variables, expressions,
  and a stop where a script error is raised. It comes with a VS Code extension, and with `scripts/dap_editor.py` for agents and
  other editors ([Debugging.md](Docs/Debugging.md)). The editor listens on one more local port for it, 7421 by default, behind
  an access token; `--debug-port 0` turns it off.
- **Sleeping bodies fall when their support goes.** Removing a joint, or destroying a body that something was jointed to or resting
  on, left a sleeping body hanging in the air.
- **Physics runs on Jolt 5.7.0.** Fast bodies (`Continuous`) with an off-center mass no longer pass through others, and contacts with
  very thin triangles are found. Simulations differ slightly from before, so input replays recorded with an older version may
  end differently.
- **Search in the editor:** the Hierarchy finds entities by name or component (`c:Light`), the Content Browser finds files in and
  below the current folder.
- **Copy and paste entities** with Ctrl/Cmd+C and V, also between scenes, projects and editors: the clipboard holds them as
  JSON text. For tools, `entity.copy` and `entity.paste`.
- **Drop files and folders onto the editor** to import them into the project. It asks before it replaces anything. For tools,
  `asset.import`.
- **Rename and move assets in the Content Browser** (F2, or drag onto a folder), folders included; what refers to them follows.
  For tools, `asset.move_folder`.
- **A dope sheet and curves** in the Property Animation window: drag, add and remove keys with the mouse, snapped to frames. An
  Animator's clip events have a timeline there too ([how](Docs/ScriptingAPI.md#timelines-in-the-editor)).
- **Animation graph states can be placed freely.** The graph file keeps their `Position`; version 0.1.0 does not open such files.
- Undoing an edit made before an asset was moved no longer brings back the asset's old path.
- **An agent benchmark** in [Benchmarks/Agents](Benchmarks/Agents/README.md): an agent builds the same six games in Suevite and
  Godot, and a program plays and scores them. It has no results yet.
- The repository moved to [github.com/ahmad-luqman/Suevite](https://github.com/ahmad-luqman/Suevite). Links to the old
  address, `AIGameEngine`, are redirected.

## 0.1.0

The first release: an early alpha. It has no shipped game behind it yet, so expect gaps ([ROADMAP.md](ROADMAP.md) lists
them) and please report what goes wrong.

- **Editor** for Windows, macOS and Linux: scenes, prefabs (nested ones and variants), materials, animation graphs,
  playing in the editor with script reloading, and export.
- **Rendering** with Vulkan: physically based materials, image-based lighting, many lights, soft shadows, ambient
  occlusion, temporal anti-aliasing, bloom, automatic exposure, FSR 1 upscaling and particles.
- **Physics** with Jolt: bodies, joints, character controllers, triggers and ragdolls, with the same results on every
  platform.
- **Animation:** glTF clips, blending, state machines, layers, inverse kinematics, spring bones, morph targets and
  retargeting.
- **Lua scripting** with input actions, timers, coroutines, events and saved data; **audio** with buses, reverb and spatial
  sound; a **game UI** for mouse, keyboard and gamepad.
- **Networking:** a host and clients over UDP, with replication, prediction and lag compensation.
- **For AI agents:** everything the editor does is a command, from the command line, over MCP or in the running editor,
  with checks an agent can assert on.
- **Export** to a macOS app, a Windows executable or a Linux AppImage (made with `appimagetool`), with the licenses of the
  third-party code in it.
- **A starter game** for new projects, which the editor offers to open or create when it starts without one, and a
  [tutorial](Docs/GettingStarted.md).

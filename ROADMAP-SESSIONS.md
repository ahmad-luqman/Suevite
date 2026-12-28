# Roadmap Sessions

The `ROADMAP.md` items grouped into single-session milestones, sorted in order of implementation, with completed
sessions retained for reference. The order follows the roadmap's priorities (P0 networking, then P1 release and proof,
P2 scale, P3 debugging and editor workflow, P4 rendering, P5 gameplay systems, P6 follow-ups), adjusted so that work a
later session depends on comes first. Sessions 1–24 were planned against the earlier roadmap; sessions 26 onward follow
the maturity assessment (`Docs/MaturityAssessment.md`) and the scope settled in `ROADMAP.md`.
Updated on 28 December 2026: sessions 1–46 have shipped, and 47–60 are planned below, each with what it has to do.

Size estimates: **S** = a day or less, **M** = a few days, **L** = a week or more.

| # | Session | Items (size) | Why here |
|---|---------|--------------|----------|
| 1 | **Character movement** ✅ | Inverse kinematics: two-bone legs and arms, look-at/aim chains, foot placement (M); animation layers, per-joint masks, additive clips (M) | Shipped. |
| 2 | **3D platformer sample** ✅ | Platformer built through the automation API with a ctest gameplay test (M); spring bones on its hair or cape (S) | Shipped. |
| 3 | **Diagnostics** ✅ | Play-mode stats overlay (S); timing for the editor's ImGui pass and the runtime blit (S); benchmark scene with frame-time thresholds on CI (M) | Shipped: overlay, host GPU timers, Release CI frame-time gates and the pre-throughput baseline (`Tests/Benchmarks`). |
| 4 | **Throughput** ✅ | GPU instancing and draw batching (M); crowd performance: cached joint bounds, animation LOD, poses evaluated on the job system (M) | Shipped: opaque GPU instancing across depth/ID, lighting and shadow passes; cached joint bounds, opt-in distance animation LOD and pose jobs. Session 3's fixed benchmark measures the gains. |
| 5 | **Game UI** ✅ | UI follow-ups: `UI.MeasureText`, clipping, rect rotation/scale, sprite sheets, viewport handles (S); more widgets: text input, dropdown, scroll view, vertical slider, explicit navigation, input-blocking panels, focus ring (M) | Shipped in [PR #41](https://github.com/ahmad-luqman/Suevite/pull/41): shared clipped/transformed layouts, menu widgets and viewport handles with snapping, undo and cancellation. |
| 6 | **Effects polish** ✅ | Particle follow-ups: soft/lit particles, rotation, random birth size/color, multi-key curves and edit preview (M); one-shot audio effects, reverb zones, high-pass/echo/distortion (S) | Shipped in [PR #42](https://github.com/ahmad-luqman/Suevite/pull/42). |
| 7 | **Asset pipeline I** ✅ | Stable asset IDs with `.meta` UUIDs (M); mesh optimization and LODs with meshoptimizer (S) | Implemented: project-local `.meta` UUIDs, scene/prefab/start-scene identity references, move/rename commands, meshoptimizer import and opt-in static mesh LODs. |
| 8 | **Asset pipeline II** ✅ | Texture compression to KTX2/BC7 (M); glTF extensions (M) | Shipped in [PR #44](https://github.com/ahmad-luqman/Suevite/pull/44): KTX2/BC7 imports and the six planned glTF extensions. |
| 9 | **Material assets** ✅ | `.bmaterial` files with thumbnails (L) | Shipped in [PR #45](https://github.com/ahmad-luqman/Suevite/pull/45): `.bmaterial` files with the full material model and UUID references, `Model.glb#material/N` references, `material.create`/`material.extract`, lossless sphere thumbnails and swatches, and a Material Editor. |
| 10 | **Animation content** ✅ | Morph targets (M); retargeting, e.g. sharing a Mixamo library across characters (M) | Shipped in [PR #46](https://github.com/ahmad-luqman/Suevite/pull/46): glTF morph targets blended in the vertex shader and animated by clips, layers and Lua, and `Animator.ClipLibraries` retargeted onto humanoid skeletons with recognised joint names (or explicit joint pairs). |
| 11 | **TAA** ✅ ([PR #47](https://github.com/ahmad-luqman/Suevite/pull/47)) | Temporal anti-aliasing (M) | Needs previous-frame data for instanced draws (session 4) and for skinned and morphed meshes (session 10). |
| 12 | **Animation authoring** ✅ | Animation graph editor for `.banimgraph` (M); property animation through the `ComponentRegistry` (M) | Shipped in [PR #48](https://github.com/ahmad-luqman/Suevite/pull/48): graph state/edge authoring through asset.write; numeric property timelines, key capture, scrubbing and runtime controls through ComponentRegistry. |
| 13 | **Ragdolls** ✅ | Passive skeleton ragdolls, joint overrides, scripted activation and get-up recovery (M). Powered ragdolls remain a follow-up. | Shipped in [PR #49](https://github.com/ahmad-luqman/Suevite/pull/49), with physics determinism and recovery coverage. |
| 14 | **Prefabs** ✅ | Prefab editing and per-instance overrides (L); native file dialogs (S) | Shipped in [PR #50](https://github.com/ahmad-luqman/Suevite/pull/50): isolated prefab editing, three-way merges that keep per-instance overrides (`prefab.overrides/apply/revert/refresh`), merges on prefab writes and scene open, and nativefiledialog-extended pickers. Nested prefabs and variants followed in session 19. |
| 15 | **Shipping I** ✅ | Project icon, version and company (S); platform packaging for `.app`, `.exe` and AppImage (M); tag-triggered release pipeline (S) | Shipped in [PR #52](https://github.com/ahmad-luqman/Suevite/pull/52): `Version`/`Company`/`Icon` project settings, `project.export {"package": true}` (.app with signing and notarization script, Windows icon and version resources, AppImage), and `release.yml` publishing Dist tools and packaged samples on `v*` tags. Windows code signing, signed macOS tools and universal binaries remain follow-ups. |
| 16 | **Shipping II** ✅ | Packed `.bpak` archive (M); crash reporting (M) | Shipped in [PR #53](https://github.com/ahmad-luqman/Suevite/pull/53): `project.export {"archive": true}` packs Assets into a zstd `Assets.bpak` whose index carries the asset UUIDs (sessions 7 and 8), mounted by the runtime under every runtime asset reader; crash reports with stack traces, the last log lines and Windows minidumps in the user data directory, plus a message box in the windowed runtime. |
| 17 | **Character animation I** ✅ | Powered ragdolls that follow the animated pose with motors (M); IK and layer follow-ups: multi-joint chains, edit-mode preview, reusable masks, state-driven layers, foot locking (S) | Shipped in [PR #66](https://github.com/ahmad-luqman/Suevite/pull/66): ragdoll motor strength, frequency, damping and torque with scripted fades; Fabrik chains, FollowTarget targets and FootLock; `.banimmask` mask assets; StateMachine layers sharing the Animator's parameters; and an edit-mode Animator preview. |
| 18 | **Character animation II** ✅ | Spring bone follow-ups: collisions, per-chain colliders, angle limits, preview (S); retargeting follow-ups: rest-pose matching, shared joint maps (S); property animation follow-ups: stepped and nested tracks (S) | Shipped in [PR #67](https://github.com/ahmad-luqman/Suevite/pull/67): spring chain `MaxAngle`, named per-chain colliders, `CollidePhysics` against physics bodies and spring bones in the edit preview; `.bjointmap` joint maps shared by clip libraries and reference clips for skeletons in other rest styles; integer, boolean, string and enum property tracks that always step, and track paths into list elements (`Layers[Upper].Weight`). |
| 19 | **Prefabs II** ✅ | Nested prefabs and variants (M) | Shipped in [PR #68](https://github.com/ahmad-luqman/Suevite/pull/68): prefab files hold nested instances and variants as records with only their overrides, expanded on read into the flat records that the three-way merge from session 14 already handles, so an inner prefab's edit reaches every tracked instance holding it (in other scenes when they open) without rewriting files. `prefab.variant`, `prefab.info`, `prefab.create {"variant": true}`, tracked nested instances in `prefab.open`, cycle and size limits, and a `FuzzPrefab` target. |
| 20 | **Shipping III** ✅ | Crash report follow-ups: Linux symbolization, alternate stacks for job threads, watchdog minidumps, startup error message boxes, a send/open action in the crash dialog (S); archive follow-ups: stream stored audio from `Assets.bpak`, compress on the job system, leave out originals replaced by `.ktx2` (S) | Shipped in [PR #69](https://github.com/ahmad-luqman/Suevite/pull/69): stored clips of 1 MiB or more stream from `Assets.bpak`; archive entries compress in parallel on the job system with byte-identical output; archived exports leave out images replaced by a `.ktx2` of the same name that nothing mentions (`keepOriginals` keeps them); crash reports gain `addr2line` source lines on Linux, a `ThreadStack` for engine threads, watchdog minidumps on Windows and an Open Report action; and the windowed runtime shows failed starts in a message box. Sending reports was left out because there is nowhere to send them. |
| 21 | **Unicode follow-ups** ✅ | Switch the roughly 75 older `std::error_code::message()` calls to `FileSystem::DescribeError`; skip and report NTFS names with unpaired surrogates in directory scans (asset registry, file watcher, exporter, content browser) (S) | Shipped in [PR #70](https://github.com/ahmad-luqman/Suevite/pull/70): every system error reaches messages as UTF-8, with a test that fails on a raw call; scans skip names no key can hold (also names that are not UTF-8 off Windows) and report them in `project.validate`, the log, command `warnings`, archived exports and the editor. |
| 22 | **Character animation III** ✅ | Powered ragdoll follow-ups: partial ragdolls whose root follows the animation, per-bone motor strengths, active balance (M); spring bone follow-ups II: physics layer filtering, continuous collision, edit-mode collisions against static bodies (S) | Shipped in [PR #71](https://github.com/ahmad-luqman/Suevite/pull/71): `KinematicRoot` rigs that keep the entity's body or character and walk with the animation, per-bone `MotorStrength`, active balance (`IsRagdollBalanced`), and spring chain `Layer`, `Continuous` and static bodies in the edit preview. |
| 23 | **Animation authoring II** ✅ | IK and layer follow-ups II: FABRIK joint limits, a mask editor, layer graph events and per-layer parameters, edit-mode ground placement (S each); retargeting follow-ups II: a joint map editor, reference poses from per-joint rotation offsets (S) | Shipped in [PR #72](https://github.com/ahmad-luqman/Suevite/pull/72): Fabrik chain `SwingAngle`, `TwistMin`, `TwistMax` and `JointLimits` measured from the rest pose; Animation Mask and Joint Map windows over one headless draft, with `animator.match_joints`; layer `Events` and `OwnParameters` with `SetAnimationLayerParameter`/`SetAnimationLayerTrigger`; `Ground` chains on static bodies in the edit preview; and pair `Offset`s that stand in for a reference pose. |
| 24 | **Property animation III** ✅ | Stable Euler serialization at exact gimbal lock, physics configuration tracks that preserve contacts, asset reference tracks (texture flipbooks), tracks on other entities (S) | Shipped in [PR #73](https://github.com/ahmad-luqman/Suevite/pull/73): `EulerFromQuat` keeps the orientation at and near gimbal lock and writes one canonical form there; bodies and colliders update in place, keeping contacts and joints, so tracks can animate each component's live fields; `Keys[].Asset` flipbooks with preloading; `Tracks[].Target` on other entities, through list element asset and entity fields at any depth. |
| 25 | **Signing** ✅ | Windows code signing with `signtool` (S); signed and notarized macOS tools and universal (arm64 + x86-64) binaries (S) | Shipped in [PR #75](https://github.com/ahmad-luqman/Suevite/pull/75): `scripts/sign-windows.py` (signtool by certificate thumbprint or a signing service's library) signs the Windows tools and samples when `WINDOWS_CERTIFICATE` is set; the macOS tools and their Vulkan libraries are signed and notarized with the samples; the macOS release is universal for macOS 13.3 and later, with universal Vulkan libraries and an x86-64 run under Rosetta; exports drop the runtime's signature (Windows) or sign ad hoc (macOS). The macOS secrets still have to be added; Windows signing in CI needs a signing service set up in place of the `.pfx` import (`WINDOWS_SIGNING_DLIB`, `Docs/Shipping.md`), since publicly trusted certificates no longer come as `.pfx` files. |
| 26 | **Networking I** ✅ | Transport, connections and replication: a pinned UDP library, an authoritative host (listen server or `SueviteRuntime --headless`), a networked-entity component with registry-declared replicated fields, snapshot deltas, `FuzzNetPacket` (L) | Shipped in [PR #78](https://github.com/ahmad-luqman/Suevite/pull/78): ENet (pinned after 1.3.18 for its fragment checks) behind a `NetTransport` with an in-process `SimulatedNetwork` for tests; an authoritative host (`--host`, headless as a dedicated server) and clients (`--connect`) with a protocol, schema and game check, a client limit, timeouts and disconnect reasons; the `Networked` component (owner and authority) and `ComponentInfo::ReplicatedFields`; spawns of whole trees with the host's UUIDs, acknowledged field deltas, despawns, and a per-connection budget shared by priority; Owner-authority entities driven by their client; `FuzzNetPacket` and a two-runtime UDP ctest. See `Docs/Networking.md`. |
| 27 | **Networking II** ✅ | `Network` Lua API with messages and RPCs, client prediction and reconciliation for characters, snapshot interpolation, lag-compensated raycasts, `net.*` automation commands with simulated latency and loss (L) | Shipped in [PR #79](https://github.com/ahmad-luqman/Suevite/pull/79): the Lua `Network` table (host, connect, disconnect, connection events, reliable and unreliable messages, RPCs a script's `Rpcs` table declares with who may call them, authority queries); interpolation of remote transforms on the host clock; `Predicted` characters moved at once on their client, from its recorded inputs on the host (`StepCharacter`, no faster than the host's steps) and corrected by replay; driven remote characters; lag-compensated `Network.Raycast` from per-tick poses; `net.host/connect/disconnect/status/link/focus/command` with in-process clients and `scene.hash` per peer; editor Play as host or client. Scene switching in a session, same-peer reconnects and client-despawn respawns moved to "Networking session gaps" in `ROADMAP.md`. See `Docs/Networking.md`. |
| 28 | **Multiplayer sample** ✅ | A small arena or co-op game built through the automation API, with a headless server-and-two-clients ctest (M) | Shipped in [PR #80](https://github.com/ahmad-luqman/Suevite/pull/80) as `Samples/Arena`: a top-down tag arena for up to four clients and a host that plays (`Game.IsHeadless`, new, says nothing renders, which on a host means a dedicated server), with predicted players spawned per peer from a prefab, lag-compensated tags by RPC, interpolated bots and scores sent by the host's RPC. `SampleArena` plays a session in one process with `net.*`; `SampleArenaNetwork` runs a headless host and two clients over UDP. It found and fixed a client that stopped driving the host's spawn of an authored networked body it had its own copy of. |
| 29 | **Release v0.1.0** ✅ | Binary downloads on a `v0.1.0` tag; a getting-started tutorial, starter template and default scene; CHANGELOG, stability policy, CONTRIBUTING, SECURITY, branch protection; third-party notices in exports (M) | Shipped as [v0.1.0](https://github.com/ahmad-luqman/Suevite/releases/tag/v0.1.0), a pre-release with the tools and the eight samples for Windows, macOS and Linux, from PRs [#82](https://github.com/ahmad-luqman/Suevite/pull/82) to [#88](https://github.com/ahmad-luqman/Suevite/pull/88). The downloads are not signed with paid certificates (see Outside the sessions). |
| 30 | **Agent sight and parity** ✅ | Headless `render.*` in the CLI and images over MCP; Simulate, Pause, Debug View and folder create/delete in the API; a token for the editor server (M); a decision on runaway scripts in exported games (S) | Shipped in four PRs from [#90](https://github.com/ahmad-luqman/Suevite/pull/90) on: `play.start {"simulate": true}`, `play.pause/resume`, `render.debug_view`, `asset.create_folder/delete_folder` and `editor.clear_thumbnails`, which the editor's own buttons run; `render.screenshot/compare/stats` in the CLI through an offscreen device started by the first render; pictures as MCP image content; and an access token the editor's server requires (`AutomationToken`), the reason the next release is 0.2.0. Exported games stay without the script limit, as `Docs/ScriptingAPI.md` explains. |
| 31 | **Agent benchmark** ✅ | A CEGame-Bench-style task set for Suevite and Godot with the same agent; tasks and harness published (M) | Shipped in [PR #95](https://github.com/ahmad-luqman/Suevite/pull/95): six games with reference solutions in both engines, and an evaluator that plays them (`Benchmarks/Agents`). In a pilot, one run each, the agent solved the same game in both engines. That shows it can build a game from Suevite's own documents, not that Suevite is better: the tasks are too easy for that. Unity, harder tasks and measured runs are session 51. |
| 32 | **Audio formats and voices** ✅ | Ogg Vorbis and Opus through libvorbis and libopus, fuzzed through `FuzzAudio` (M); a voice cap with priorities, a master limiter and raycast occlusion (M) | Shipped in three PRs from [#97](https://github.com/ahmad-luqman/Suevite/pull/97) on: `xpcall` handlers that never return are stopped (left over from session 30); Ogg Vorbis and Opus clips through a decoder of our own, as miniaudio's wrappers trust a chained file's first stream; and `MaxVoices` with `AudioSource.Priority` (silenced sources keep their place), a limiter after `Master`, `AudioSource.Occlusion` by raycast, and `Audio.GetStats`/`audio.stats`. HRTF and sound that bends around corners are left out. |
| 33 | **One real game** ✅ | About 30 minutes of content with real art and characters, built mostly by an agent, packaged on all three OSes (L, 2–4 weeks, several sessions) | Shipped in six PRs from [PR #100](https://github.com/ahmad-luqman/Suevite/pull/100) on: [Emberfall](Samples/Emberfall/README.md), four levels, a boss, menus, music and saves, played through by a bot in CI. It brought `Animator.HiddenNodes` and `Time.SetScale`; what else it missed is in `ROADMAP.md`. |
| 34 | **Scale I** ✅ | A realistic benchmark scene with CI frame-time gates, profiled (S); cached world transforms, linear mass destruction, physics sync of moved bodies only, fixed-step interpolation (M) | Shipped in three PRs from [PR #107](https://github.com/ahmad-luqman/Suevite/pull/107) on: a [level-sized benchmark](Tests/Benchmarks/README.md) with budgets for each part of a frame, updates and rendering in about 55% and 67% of the time, clearing 10,000 bodies nine times faster, and `InterpolatePhysics`, with which Emberfall runs its physics at 60 Hz instead of 240. |
| 35 | **Scale II** ✅ | A GPU suballocator, memory budget and eviction, `Scene.Load` releasing unused assets (M); importance-based light selection past 256 point lights (S) | Shipped in three PRs from [PR #111](https://github.com/ahmad-luqman/Suevite/pull/111) on: past the light budget the most important lights in view are drawn, meshes and textures share GPU heaps within a budget (`GpuMemoryBudget`, or the driver's) and idle ones are evicted, and a scene load releases what only the old scene used. |
| 36 | **Occlusion culling** ✅ | GPU two-phase HZB culling or CPU culling against baked occluders, chosen from the session 34 profile (L) | Neither: a software depth buffer on the CPU, drawn every frame from the largest opaque meshes, hides meshes, lights and sun shadow casters without baking or changing a pixel. The [level benchmark](Tests/Benchmarks/README.md)'s frame takes 43% of the time. |
| 37 | **Script debugging** ✅ | Lua stack traces on every protected call (S); a per-script and per-callback Lua profiler with Tracy zones (M) | Shipped in [PR #115](https://github.com/ahmad-luqman/Suevite/pull/115). Most errors had a trace by then, from sol2; they now share one message handler and one form, and metamethods, caught endless loops and errors that are not text have one too. `script.profile`, the stats overlay and Tracy show the time per callback. |
| 38 | **Lua debugger** ✅ | A Debug Adapter Protocol server in the editor, for VS Code and agents (L) | Shipped in [PR #116](https://github.com/ahmad-luqman/Suevite/pull/116): breakpoints with conditions, hit counts and log messages, stepping through calls and coroutines, variables, expressions and a stop at uncaught errors ([Docs/Debugging.md](Docs/Debugging.md)), with a VS Code extension and `scripts/dap_editor.py` for agents and other editors. Exported games have no debugger. |
| 39 | **Editor workflow** ✅ | Search, copy/paste, OS file drop, GUI rename and move (M); a curve and dope-sheet editor and free graph node placement (M) | Shipped in two PRs from [PR #119](https://github.com/ahmad-luqman/Suevite/pull/119) on: search, copy and paste as JSON text, imports by file drop, renames and moves of files and folders; then a dope sheet, curves, a clip event timeline and graph states placed by hand. Undo now follows moved assets. Curves have no tangents yet. |
| 40 | **Custom shaders** ✅ | User materials with their own GLSL fragment code against a documented interface, errors in `project.validate` (L) | Shipped in [PR #122](https://github.com/ahmad-luqman/Suevite/pull/122): `.bshader` surface code with parameters, textures and unlit or custom lighting ([Docs/CustomShaders.md](Docs/CustomShaders.md)), compiled into every mesh pass, with errors by file and line in `project.validate`, `asset.write` and `shader.info`. Moving vertices and reading the scene behind a surface remain follow-ups. |
| 41 | **Fog** ✅ | Height fog, then froxel volumetric fog lit by the clustered lights and shadows (M) | Shipped in [PR #123](https://github.com/ahmad-luqman/Suevite/pull/123): a `Fog` component with exact height fog on surfaces, sky, glass and particles, and a volume without history lit by the sun's cascades and the clustered lights with their shadows ([Docs/Rendering.md](Docs/Rendering.md#fog)). |
| 42 | **Global illumination** ✅ | One MoltenVK-friendly technique: baked irradiance probes or compute-updated DDGI-style probes (L) | Shipped in [PR #124](https://github.com/ahmad-luqman/Suevite/pull/124): `IrradianceVolume`s of baked probes with DDGI-style visibility, pictured by the engine's own renderer with several bounces (`lighting.bake`) ([Docs/Rendering.md](Docs/Rendering.md#baked-indirect-light)). |
| 43 | **Reflection probes and SSR** ✅ | Box-projected cubemap probes captured in the editor, then screen-space reflections (L) | Shipped in [PR #125](https://github.com/ahmad-luqman/Suevite/pull/125): `ReflectionProbe`s pictured by `lighting.bake` with the baked indirect light, and `PostProcess.SSREnabled` tracing the picture's depths without history, falling back to them ([Docs/Rendering.md](Docs/Rendering.md#reflection-probes)). |
| 44 | **Navigation** ✅ | Recast/Detour behind a component: navmesh baking in the editor and through automation, agents with avoidance, Lua path queries, debug drawing (L) | Shipped in [PR #126](https://github.com/ahmad-luqman/Suevite/pull/126): `NavMesh`es baked from static colliders (`navigation.bake`, or Lua for built levels) into a checked file, and `NavAgent`s walking on them through characters or by themselves ([Docs/Navigation.md](Docs/Navigation.md)). |
| 45 | **Character follow-ups** ✅ | IK and retargeting follow-ups III (S); spring bone follow-ups III (S); powered ragdoll follow-ups II (M) | Shipped in [PR #127](https://github.com/ahmad-luqman/Suevite/pull/127): joint limits for `TwoBone` chains and end joints with viewport gizmos, skeleton pictures in the mask and joint map windows, `WholeBones` springs, still kinematic bodies in the edit preview, ragdolls that step to keep their balance and several kinematic joints. |
| 46 | **Networking session gaps** ✅ | Scene changes with every client and reconnecting as the same peer (M); smooth corrections, entities a client destroyed, the owner's speed limit and scale (S) | Shipped in two PRs, [PR #128](https://github.com/ahmad-luqman/Suevite/pull/128) and [PR #129](https://github.com/ahmad-luqman/Suevite/pull/129): `Scene.Load` on the host takes the clients along, a token brings a client back as the peer it was, and corrected characters glide ([Docs/Networking.md](Docs/Networking.md)). |

## Status (28 December 2026)

- **Shipped outside the sessions:**
  - The fix for glTF primitives that share index accessors ([PR #64](https://github.com/ahmad-luqman/Suevite/pull/64)).
  - UTF-8 command-line arguments and paths on Windows ([PR #65](https://github.com/ahmad-luqman/Suevite/pull/65)).
  - The five defects of the maturity assessment ([PR #74](https://github.com/ahmad-luqman/Suevite/pull/74)): physics
    overflow reporting and temporary memory sized from capacity, an instruction limit for scripts in the editor and the
    CLI, non-JSON connections closed by the editor server, and undecodable clips refused by `project.validate`. Its
    residuals were in sessions 30 and 32.
- **Shipped in sessions:** sessions 1–46. The table links the PRs of the later ones; sessions 19–38 are in [PR #68](https://github.com/ahmad-luqman/Suevite/pull/68), [#69](https://github.com/ahmad-luqman/Suevite/pull/69),
  [#70](https://github.com/ahmad-luqman/Suevite/pull/70), [#71](https://github.com/ahmad-luqman/Suevite/pull/71),
  [#72](https://github.com/ahmad-luqman/Suevite/pull/72), [#73](https://github.com/ahmad-luqman/Suevite/pull/73),
  [#75](https://github.com/ahmad-luqman/Suevite/pull/75), [#78](https://github.com/ahmad-luqman/Suevite/pull/78), [#79](https://github.com/ahmad-luqman/Suevite/pull/79), [#80](https://github.com/ahmad-luqman/Suevite/pull/80),
  the [v0.1.0 release](https://github.com/ahmad-luqman/Suevite/releases/tag/v0.1.0), four PRs from [#90](https://github.com/ahmad-luqman/Suevite/pull/90) on, [#95](https://github.com/ahmad-luqman/Suevite/pull/95), three from [#97](https://github.com/ahmad-luqman/Suevite/pull/97) on, six from [#100](https://github.com/ahmad-luqman/Suevite/pull/100) on, three from [#107](https://github.com/ahmad-luqman/Suevite/pull/107) on, three from [#111](https://github.com/ahmad-luqman/Suevite/pull/111) on, [#114](https://github.com/ahmad-luqman/Suevite/pull/114), [#115](https://github.com/ahmad-luqman/Suevite/pull/115) and [PR #116](https://github.com/ahmad-luqman/Suevite/pull/116).
  Session 25's pipeline signs once the certificates are set up (`Docs/Shipping.md`); until then it signs macOS ad hoc and
  leaves Windows unsigned.
- **Next:** session 47, decals. Version 0.2.0 waits until more features are in (Outside the sessions).

## Planned sessions

In order. Each starts with a plan of its own, which may change the details here, and ends as every session does: unit tests,
feature-test checks for what Lua and the automation API reach, docs, a changelog line and green CI.

| # | Session | Size | Why here |
|---|---------|------|----------|
| 47 | Decals | L | One of the two largest gaps of the assessment; Emberfall can use it at once |
| 48 | Navigation follow-ups | M | Emberfall's enemies cannot walk around a wall yet |
| 49 | Custom shader follow-ups | M | Wind and water, which terrain needs |
| 50 | Terrain and large coordinates | L | The other large gap |
| 51 | Agent benchmark II | M | Tests the claim Suevite exists for, with the systems above to set harder tasks on |
| 52 | Game UI text | M | Games in more languages; session 53 draws its text |
| 53 | Text in 3D | L | After shaping and fallback fonts, so that text is laid out in one place |
| 54 | Baked light follow-ups | M | Day and night in baked levels |
| 55 | Asset import settings and FBX | M | Less work outside the engine for downloaded assets |
| 56 | Motion and animation follow-ups | M | Three small gaps and clip compression |
| 57 | Vehicles and cloth | M each | Jolt has both; vehicles want terrain to drive on |
| 58 | HDR output | L | Changes the end of every frame, so after the passes above |
| 59 | Cross-platform export | M | Takes its runtimes from a release |
| 60 | Networking III | L | Large worlds first need terrain; lockstep needs determinism beyond physics |

### 47. Decals (L)

Bullet marks, blood, cracks, dirt and signs, projected onto the surfaces inside a box. Two PRs.

- [x] Keep decal textures together with mipmaps: two texture arrays instead of an atlas, so no neighbor can show at the edges.
- [x] A `Decal` component: albedo, normal, roughness, metallic and emissive, opacity, priority, fades by distance and by angle.
- [x] Cull decals into the light clusters' grid, and blend them into the surface before it is lit, in custom shaders too.
- [x] A switch on meshes for receiving decals, off by default for animated models.
- [x] The box in the scene view, the inspector, and decals in light and reflection bakes.
- [ ] Second PR: one Lua call that places a mark where something hit, with a fade-out and a limit that removes the oldest; sword
  and blood marks in Emberfall; a benchmark with many decals.
- **Not in it:** glass and particles, marks that stick to bending skin, decal normals in SSAO and screen-space reflections.
- **Done when** a wall with overlapping decals matches the CPU's formulas at every pixel (`DecalGPU`, stricter than a stored picture), a scene without decals renders the same pixels as
  before, and the cost of many is measured.

### 48. Navigation follow-ups (M)

- [ ] Links between parts of a mesh: jumps, ladders and doors, with an event so that a script can play the movement.
- [ ] Obstacles that cut the mesh while they move or open (Detour's tile cache, or single tiles baked again).
- [ ] Areas with costs, such as mud or danger, and agents that may not enter some.
- [ ] Emberfall's enemies on a `NavMesh`, in place of steering by short casts.
- [ ] Shared embedded textures (S, on its own): models that embed equal images load them once.
- **Done when** an Emberfall enemy walks around a wall and through a door that opens, in a test.

### 49. Custom shader follow-ups (M)

- [ ] Moving vertices (wind, waves) in every pass, shadows and picking too, with motion vectors for TAA.
- [ ] Occlusion culling and bounds that stay right for meshes that move this way.
- [ ] Reading the scene's color and depth behind a surface: refraction, shorelines.
- [ ] Shaders for particles and for the whole screen.
- [ ] A water and a foliage example in `Docs/CustomShaders.md`.
- **Done when** both examples render without ghosting, holes or validation errors.

### 50. Terrain and large coordinates (L)

- [ ] A heightfield terrain component with levels of detail and no cracks between them.
- [ ] A Jolt heightfield collider, and terrain in navigation bakes.
- [ ] Materials blended by painted weights, and decals and fog on them.
- [ ] Sculpting and painting in the editor, and the same through automation commands.
- [ ] Foliage instancing with density and distance, swaying with session 49's wind.
- [ ] Camera-relative rendering, then moving the origin, for places far from it.
- **Done when** a character walks across a terrain of several kilometers without jitter, within the frame-time budget.

### 51. Agent benchmark II (M)

- [ ] Harder tasks: physics stacks, animated characters, navigation, several scenes, changes to a larger project.
- [ ] Decide on Unity (its Personal license and batch mode), and build its adapter and references if it is in.
- [ ] Reference solutions in every engine, which prove that each task can be solved.
- [ ] Several measured runs of each task, with time and tokens, and the results published whatever they say.
- **Decision for the user first:** Unity, and how much the runs may cost.
- **Done when** the results tell the engines apart, or show that they do not.

### 52. Game UI text (M)

- [ ] Text shaping (HarfBuzz) and fallback fonts, so that a missing character comes from another font.
- [ ] Right-to-left text, in labels and in text inputs.
- [ ] IME input for Chinese, Japanese and Korean.
- [ ] String tables and a language setting that a game can change while it runs.
- [ ] A check in `project.validate` for missing translations and missing characters.
- **Done when** a test menu reads correctly in English, Arabic and Japanese.

### 53. Text in 3D (L)

- [ ] A text component in the world, using session 52's fonts and layout.
- [ ] Letters that stay sharp near and far (distance fields), lit or unlit, and optionally facing the camera.
- [ ] Depth, fog, shadows and picking as for other surfaces.
- **Done when** a sign is sharp both close up and across a room, in golden pictures.

### 54. Baked light follow-ups (M)

- [ ] Several bakes of one scene, blended from Lua: day and night, a lamp on and off.
- [ ] Baking in the background with progress and cancel.
- [ ] A choice per entity whether bakes see it.
- **Done when** a room fades between two bakes in Play, and the editor stays usable while it bakes.

### 55. Asset import settings and FBX (M)

- [ ] Import settings per asset in its `.meta` file: scale, axes, LODs, compression.
- [ ] An inspector for them, automation commands, and a reimport when they change.
- [ ] FBX through a converter step, with its license checked first.
- **Done when** a downloaded FBX character plays its animation without tools outside the engine.

### 56. Motion and animation follow-ups (M)

- [ ] Clip compression: keyframe reduction and quantized tracks, with the error measured (M).
- [ ] Curve tangents for property animation, edited in the curve view (S).
- [ ] Ragdolls and kinematic platforms interpolated with `InterpolatePhysics` (S).
- **Done when** Emberfall's clips take clearly less memory with no visible change.

### 57. Vehicles and cloth (M each)

- [ ] Wheeled vehicles: suspension, engine, gears, steering and tire grip as components, with a Lua API.
- [ ] Vehicles as part of networking and `scene.hash`.
- [ ] Cloth pinned to an entity or to joints, colliding with bodies.
- [ ] A small driving sample.
- **Done when** a car drives a course in a test, with the same state hash on every platform.

### 58. HDR output (L)

- [ ] HDR swapchains where the system has them (HDR10 and scRGB on Windows, EDR on macOS), and SDR as before elsewhere.
- [ ] A tonemapper for the display's brightness, and settings for it in `Graphics`.
- [ ] UI and screenshots at the right brightness.
- **Needs** an HDR display on each system to check by eye.
- **Done when** HDR works on Windows and macOS and SDR pictures have not changed.

### 59. Cross-platform export (M)

- [ ] Export for another desktop system than the host's, from the runtimes a release publishes, with their checksums checked.
- [ ] Icons, versions and permissions of each system written from any host.
- [ ] Clear errors for what only the target can do, such as signing.
- **Needs** a release that matches the engine: 0.2.0 or later.
- **Done when** packages for all three systems made on one of them start on the others in CI.

### 60. Networking III (L)

- [ ] Interest management: a client gets only what is near or relevant to it.
- [ ] Quantized rotations and positions in snapshots, and byte limits on what a client sends.
- [ ] Encryption with keys from an authenticated handshake, which also protects the reconnect token, and IPv6.
- [ ] A study of what lockstep or rollback needs (IK uses libm, Lua is not checked), before building either.
- **Done when** a large scene with many clients stays within its bandwidth budget in a test.

## Later (not planned in detail)

- Motion matching (L)
- Procedural creatures (L)
- Mobile (L) and web (L), only after a release and the real game; see `ROADMAP.md`, Scope.

## Outside the sessions

- **Release 0.2.0 (on hold).** Postponed on 28 December 2026 until more features are in.
  - [ ] Open 0.1.0's projects and a 0.1 saved game in the new version, and start the editor with fresh settings.
  - [ ] Play Arena by hand with two players and lag: how corrections look, and reconnecting.
  - [ ] Set the version, order the changelog with the highlights first, and check the packages, Emberfall's too.
  - [ ] Start the Windows and Linux packages by hand, then tag, check the draft and publish it.
- **Real-GPU smoke tests (P1).** This needs NVIDIA, AMD and Intel hardware on Windows and native Linux. Run it whenever
  that hardware is available; an AWS g4ad instance covers AMD. It also covers PR #69's Windows crash paths (deadline
  thread, watchdog timeouts, Open Report), which are only compile-tested. The procedure is in `Docs/TestedHardware.md`.
- **Signing certificates (P1).** The pipeline signs once its secrets are set (`Docs/Shipping.md`). This needs a paid Apple
  Developer account and a Windows code signing certificate; until then both systems warn before a download first runs.
- **Wayland testing.** This is a manual check on Ubuntu 24.04.
- **GPU particle simulation (M).** This is conditional: it gets a session only if particle counts start to demand it.
- **Soft six-DOF rotation limits.** This is blocked until Jolt adds springs to rotation limits.

## Ordering notes

- **Networking comes first by decision.** It was settled with the scope on 8 November 2026, ahead of the assessment's
  own order, which put release and proof first. The sample (session 28) keeps it honest: a layer without a game is not
  done.
- **Release before the benchmark, and agent sight before both.** Outside agents need binaries, and a benchmark run
  with the headless render gap open would measure a known weakness rather than the engine.
- **The real game before scale and rendering.** It will find problems no plan lists, and those may reorder sessions
  34–45. Audio formats come just before it because real content needs compressed music.
- **Benchmarks before optimizations.** As session 3 came before session 4, session 34's scene comes before transforms,
  memory and occlusion culling, so every gain is measured.
- **Custom shaders before fog, GI and reflections.** Teams cannot work around missing shaders, and the later passes
  should be written once against the material interface that session 40 defines.
- **Three items came early in sessions 1–24 because later work depended on them:** benchmarks before instancing,
  clipping before scroll views, and stable IDs before material assets and the archive.
- **TAA came late on purpose.** Motion vectors have to know where every vertex was in the previous frame, which
  affects the instancing, skinning and morph code. Doing those first meant the reprojection code was written once.
- **Each session is sized like recent milestone PRs:** most pair one M item with one S or M item, and the L
  items run alone. The real game is the exception: it spans several sessions.

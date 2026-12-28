# Navigation

Characters that find their way around walls and each other. A `NavMesh` component holds where agents of one size can walk,
baked from the level's static colliders, and a `NavAgent` walks where a script sends it. Suevite uses
[Recast and Detour](https://github.com/recastnavigation/recastnavigation) for it.

## A first agent

Give the floor and walls colliders (`RigidBody` with `Type` `Static`, the default, plus a collider). Put a `NavMesh` with its box around them, bake
it, and add a `NavAgent` to whoever should walk:

```json
[{"command":"entity.create","params":{"name":"NavMesh","components":{"NavMesh":{"Size":[40,6,40]}}}},
 {"command":"navigation.bake"},
 {"command":"entity.create","params":{"name":"Guard","components":{"Transform":{"Translation":[0,1,0]},"Mesh":{"Mesh":"builtin://Capsule"},"CapsuleCollider":{},"CharacterController":{},"NavAgent":{"BaseOffset":1}}}},
 {"command":"scene.save"}]
```

```lua
function Guard:OnUpdate(dt)
	self.Entity:NavigateTo(self.Player.WorldPosition)
	if self.Entity:GetNavigationStatus().State == "Arrived" then
		self:Attack()
	end
end
```

In the editor, *Create > Nav Mesh* and *Create > Nav Agent* make both, and the inspector's **Bake** button bakes the selected mesh.

## The mesh

| Field | Meaning |
|-------|---------|
| `Size` | The box, in meters, centered on the entity. Its scale stretches the box only |
| `AgentRadius`, `AgentHeight` | How far the mesh keeps from walls and edges, and the room it needs above. Use those of the largest agent |
| `MaxSlope`, `StepHeight` | The steepest ground (degrees) and the highest step agents walk over. Match the `CharacterController`'s `SlopeLimit` and `StepHeight` |
| `CellSize` | The detail of the measurement; vertically it is half as large. Smaller cells fit narrow doors better and bake longer |
| `Layer` | Colliders on [physics layers](ScriptingAPI.md#layers-and-continuous-collision) that do not collide with this one are left out |
| `Mesh` | The baked file (`.bnavmesh`), set by the bake |

- `navigation.bake` bakes every enabled `NavMesh`, or one with `entity`. It writes `<scene>_Navigation/<entity ID>.bnavmesh` beside the
  scene; save the scene afterwards. It needs no GPU. The same colliders always give the same file.
- **Bake again after moving walls.** `navigation.info` and `project.validate` say when colliders in the box changed since.
- Only static bodies count. Triggers, dynamic and kinematic bodies, and characters do not, so a door that opens belongs on a
  kinematic body: agents plan their way through it.
- The mesh is in the entity's own space and moves with it, so a level built from prefabs can be placed anywhere.
- One mesh covers up to 1,024 tiles of 128 × 128 cells: about 600 × 600 m with the default cells. A way never leads from one mesh to another.
- Agents of very different sizes need a mesh each, over the same ground. An agent uses the one with the smallest `AgentRadius`
  that is at least its `Radius`.
- A gap must be wider than two radii by three or four cells for a way through it: 1.6 m for `AgentRadius` 0.5 and the default cells. Lower either for
  narrower doors.
- The mesh lies on the ground to within about one cell's height.

## Agents

| Field | Meaning |
|-------|---------|
| `Speed`, `Acceleration` | Meters per second, and per second squared |
| `TurnSpeed` | Degrees per second it turns its forward (-Z) towards where it walks. 0 leaves its rotation to you |
| `StoppingDistance` | It has arrived this close to its destination |
| `Radius`, `Height` | What other agents keep clear of |
| `BaseOffset` | How far the entity's origin is above its feet: 1 for a capsule 2 m tall whose origin is in its middle |
| `Avoidance` | `Off`, `Low`, `Medium` or `High`: how carefully it plans around other agents |

- With a `CharacterController`, the agent calls `Move` for you: gravity, steps and collisions work as always, and pushes are taken into
  account. Do not call `Move` yourself while it walks.
- Without one, the agent moves the entity itself. A `RigidBody` must then be `Kinematic`; with another type the agent stays where it is and
  the log says so.
- An agent without a destination is only in the way: others walk around it. That suits a player's character too.
- States: `Idle`, `Moving`, `Arrived`, and `Blocked` when there is no way: the agent then goes as near as it can. It goes on by itself when a new
  bake opens a way.
- Agents sent to one place gather around it, and each counts as arrived.
- Up to 1,024 agents walk on one mesh.
- In a network session, an agent moves on the peer that decides its entity (`Network.HasAuthority`). Replicate its `Transform` as usual.
- Two runs with the same steps move agents alike on one machine. Avoidance uses the platform's trigonometry, so other systems may differ in the last bits.

## From Lua

```lua
entity:NavigateTo(position)          -- every frame is fine, as in a chase
entity:StopNavigation()
entity:GetNavigationStatus()         -- { State, Destination, Velocity, RemainingDistance, Path }

Navigation.FindPath(from, to)        -- { Points, Complete, Length }, or nil off the mesh
Navigation.FindNearest(position)     -- the nearest ground, or nil
Navigation.Raycast(from, to)         -- { Hit, Point, Normal } along the ground, or nil
Navigation.RandomPoint()             -- anywhere
Navigation.RandomPoint(center, 8)    -- within 8 m, with a way there
Navigation.Draw()                    -- lines, this frame
```

The queries take a last argument `{ MaxDistance = 5, AgentRadius = 0 }`: how far the places may be from the mesh, and the size of agent to ask for.
`RandomPoint` uses the game's random numbers, so replays repeat.

A level built by a script has nothing to bake beforehand. `Navigation.Bake(entity)` bakes a `NavMesh` while the game runs, from the
colliders as they are then, and uses it until the scene ends. The game waits for it: a 20 × 20 m room takes milliseconds, a large level can take seconds.

```lua
self:BuildRooms()
local ok, reason = Navigation.Bake(Scene.FindEntityByName("NavMesh"))
```

## Seeing it

Select a `NavMesh` in the editor to see its box and mesh, or a `NavAgent` to see its size and, during Play, its way (*Overlays > Navigation Gizmos*).
`navigation.path` returns a way between two places, and `navigation.info` lists each agent's state while the game runs.

## Not there yet

Jumps and ladders between parts of a mesh, obstacles that cut into the mesh while they move, and areas that cost more to cross.

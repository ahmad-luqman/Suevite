# Skyroll (Suevite sample)

A rolling ball race on tracks high above the sea. The ball rolls by itself; steer it through the curves, jump the gaps, collect
coins and keep out of the way of hammers, sliding blocks and bumpers. A fall costs time: the ball returns to the last checkpoint.
A level gives a star for finishing, one for four fifths of its coins and one for its time.

Play: `build/bin/SueviteRuntime --project Samples/Skyroll`.

| | Keyboard | Gamepad | Mouse |
|---|---|---|---|
| Steer | A and D, or the arrows | left stick | hold the left button and drag |
| Faster, slower | W and S, or the arrows | right and left trigger | |
| Jump | Space | A | right button |
| Pause | Escape | Start | |

## How it works

- **The track** is laid out from pieces in `Tools/levels.py` (`curve(60, 42, -3)`: 60 degrees to the right at a radius of 42 m,
  3 degrees down). `Tools/course.py` blends them into one line without kinks, banks the curves and sweeps the deck, rails and
  body along it into a `.glb`; the deck and the rails are static `MeshCollider`s. It refuses a track that runs through itself. The
  same line goes into `Assets/Scripts/Tracks` as a Lua module, which `Lib/Track.lua` reads: where the ball is along the track and
  across it, where ahead is, where the deck is missing.
- **The ball** (`Ball.lua`) is a sphere without friction or rotation that its script accelerates along and across the track, so the
  same input does the same everywhere and a touch of a rail never sends it spinning. What rolls is a second entity, turned by the
  distance covered, with its axis led back across the track. Jumps count a little before landing and after an edge.
- **The camera** (`FollowCamera.lua`) follows along the track, not along the ball's own way, so steering never swings the view.
- **What moves** (`Hammer.lua`, `Mover.lua`, `Spinner.lua`) are kinematic bodies whose place depends on the level's clock alone.
- **Looks** come from four surface shaders in `Assets/Shaders`: the deck's pattern in meters along the track, the striped rails,
  the ball and the sea.
- **`Level.lua`** holds the rules: the countdown, coins, checkpoints, falls, stars, the pause menu and the HUD.

## Changing it

```bash
uv run Tools/build_game.py            # tracks, materials and build_scene.json (--assets: models, sounds, skies and pictures, too)
../../build/bin/suevite --project . batch build_scene.json
python3 Tools/write_tests.py          # the gameplay tests
```

Change the levels there, never in the scenes: the batch writes those anew. `Tools/prepare_music.py` encodes the music.

## The gameplay tests

- `test_game.json` (`SampleSkyroll`) plays with injected keys, a gamepad and the mouse, and checks every control and rule: steering,
  jumping once per landing, braking, coins, falls with and without a checkpoint, crates, pads, bumpers, hammers, the pause menu.
- `test_coral_coast.json` (`SampleSkyrollCoralCoast`) lets a bot (`TestBot.lua`) play the level. It answers in place of the player's
  input, so the ball keeps to the game's rules, and it must take all three stars without a fall.

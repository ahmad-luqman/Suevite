# Skyroll (Suevite sample)

A rolling ball race on tracks in the sky: nine levels in three worlds, a tropical coast, a land of sweets and a city at night. The
ball rolls by itself; steer it through the curves, jump the gaps, collect coins and keep out of the way of hammers, turning bars,
sliding blocks and bumpers. A fall costs time: the ball returns to the last checkpoint. A level gives a star for finishing, one for
four fifths of its coins and one for its time, and opens the next one. Coins buy other balls.

Play: `build/bin/SueviteRuntime --project Samples/Skyroll`. To make a package for your desktop (an app, an executable or an
AppImage), build a `Dist` configuration first (`scripts/build.sh Dist`):

```bash
build-dist/bin/suevite --project Samples/Skyroll project.export '{"output": "Dist/Skyroll", "package": true, "archive": true, "smokeTestFrames": 120}'
```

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
- **Looks** come from four surface shaders in `Assets/Shaders`: the deck's patterns (lanes, a checkerboard, a grid of light), the striped
  rails, the balls and the sea.
- **Gaps** are at most as wide as a jump at the speed of the level reaches. A wider one has a jump pad across the whole deck,
  which throws every ball just as far, whether it came boosted or braking.
- **`Level.lua`** holds the rules: the countdown, coins, checkpoints, falls, stars, the pause menu and the HUD. `Title.lua` is the
  title screen with its pages for levels, balls and settings.
- **`Lib/Save.lua`** keeps the progress with `Storage`: coins, balls, the best of each level and the settings. One that cannot be
  read is left aside for a new game.

## Changing it

```bash
uv run Tools/build_game.py            # tracks, materials and build_scene.json (--assets: models, sounds, skies and pictures, too)
../../build/bin/suevite --project . batch build_scene.json
python3 Tools/write_tests.py          # the gameplay tests
```

Change the levels there, never in the scenes: the batch writes those anew. `Tools/prepare_music.py` encodes the music, and
`Tools/make_icon.py` renders the icon from the title screen.

## The gameplay tests

- `test_game.json` (`SampleSkyroll`) plays with injected keys, a gamepad and the mouse, and checks every control and rule: steering,
  jumping once per landing, braking, coins, falls with and without a checkpoint, crates, pads, bumpers, hammers, the pause menu.
- `test_title.json` (`SampleSkyrollTitle`) goes through the menus with the keys: a new game, a finished level opening the next, the
  shop, the settings, coming back another day, the end of the last level and a damaged saved game.
- `test_<level>.json` (`SampleSkyroll<Level>`) lets a bot (`TestBot.lua`) play each level. It answers in place of the player's input,
  so the ball keeps to the game's rules, and it must take all three stars without a fall, at 30 frames per second.
- `test_playthrough.json` (`SampleSkyrollPlaythrough`, Release builds only) is the whole game in one session: from a new game
  through the menus and all nine levels to every star, and a ball bought with the coins.

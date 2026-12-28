# dice game

A two-player dice game in C++17: you against a bot, with dice that tumble in
3D. It builds as a native desktop app (GLFW + OpenGL 3.3) and for the web
(Emscripten + WebGL 2).

Try the WASM version of the game here: https://ahgamut.github.io/dice-game

![](./assets/game_screenshot.png)

## Rules

There are 2 to 6 dice on the table (d4, d6, d8, d10, d12, d20; the d10 shows
0 to 9). Each turn a coin flip decides who picks first: that player takes one
die, then the other player takes one of the rest (with two dice, the one
left). All dice are rolled, and each player adds their own die's value to
their score; the other dice score for nobody. The first player to reach the
target score wins. If both reach it on the same turn, the higher total wins;
equal totals mean play continues.

## Controls

| Action | Mouse | Keys |
|---|---|---|
| Leave the title screen | Start | Space / Enter |
| Choose the game (selection screen) | level buttons and the slider under them, target score slider (up to 500), shape counters (2 to 6 dice) | |
| Start the game (selection screen) | Play | Space / Enter |
| Take a die (when it's your pick) | the "Take" buttons | 1 to 6 (the die's place in the tray) |
| Look at all of a die's faces (during the picks) | click the die, then drag it in its window to turn it | Escape closes |
| Roll | Roll | Space / Enter |
| Next turn | Next turn | Space / Enter |
| Play again (game over) | Play again | Space / Enter |

Dice get their colors at random each time the game starts (red, blue,
green, orange, purple, teal, pink, charcoal; never two alike), and keep them
until it closes.

The Settings window (button on the scoreboard) chooses the bot (greedy goes
by the faces' average, running-mean also learns from the rolls it sees,
random picks blindly) and the seed
for the next game, the roll speed and bot thinking time, the shadow options,
and has a debug section (gravity, trajectory overlay, GL info).

## How it works

- **The random number generator decides every value; physics is only the
  animation.** A roll first samples every die's value and a throw seed. Jolt
  Physics then pre-simulates the roll: each die gets a random kick from where
  it lies on the table and tumbles to a new spot. During playback each die's labels
  are rotated by one of its shape's symmetries (12 for a d4, 24 for a d6 or
  d8, 10 for a d10, 60 for a d12 or d20), so the sampled value is on the face
  that physically landed up (on a d4, the corner pointing up). A die keeps
  its old labels until it is tumbling, then switches to the new ones, so the
  numbers never visibly jump. Dice that come
  to rest leaning on a wall or another die get a small "magic hop" inside the
  same simulation.
- **Everything is reproducible from a seed.** The RNG is xoshiro256\*\*
  (seeded with splitmix64), with independent streams per turn for the coin
  flip, the values, the throw and the bot. No `std::` distributions are
  used, because they differ between standard libraries. Jolt is built with
  `CROSS_PLATFORM_DETERMINISTIC`, so a throw seed gives bit-identical
  trajectories natively and in WebAssembly. Multiplayer can build on this
  later by syncing seeds and picks.
- **Layers.** Each layer depends only on the ones above it:

  | Layer | Contents | Depends on |
  |---|---|---|
  | `core/` | rules (`Match`), RNG, values, distributions, bots | nothing |
  | `sim/` | Jolt pre-simulation, playback, d6 face relabeling | core, Jolt |
  | `gfx/` | rounded die meshes, camera, label atlas (numbers rendered from the UI font), light frustum (no GL), plus the OpenGL renderer with shadow mapping | sim, glm |
  | `app/` | `GameFlow` (the match at screen pace, headless and tested) and the ImGui front end | all of the above, hello_imgui |
  | `cli/` | `dice_cli`, a headless driver for the rules (and optionally the sim) | core |

  Headers are in `include/dice/<layer>/`, sources in `src/<layer>/`, and
  tests in `tests/`.

## Getting the source

The dependencies are git submodules in `third_party/` (hello_imgui with
Dear ImGui, JoltPhysics, glm, glfw):

```
git clone <repo-url> dice-game
cd dice-game
git submodule update --init --recursive
```

## Building

Every build uses a CMake preset, with its build directory in
`build/<preset>`:

| Preset | Builds | Needs |
|---|---|---|
| `native-release`, `native-debug` | the game, `dice_cli`, all tests | C++17 compiler, GL/X11/Wayland dev packages |
| `web-release`, `web-debug` | the game for the browser (and the tests for node) | Emscripten |
| `cli` | core-only `dice_cli` (play/stats) and `core_tests` | C++17 compiler |
| `sim` | `dice_cli` with the `sim` mode, `core_tests`, `sim_tests`, `app_tests` | C++17 compiler |
| `web-cli`, `web-sim` | the same as `cli` / `sim`, for node | Emscripten |

### Native

Host packages on Fedora:

```
sudo dnf install libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel \
    mesa-libGL-devel wayland-devel libxkbcommon-devel
```

Then:

```
cmake --preset native-release
cmake --build --preset native-release
build/native-release/dice_game
```

The native build of Jolt uses AVX2, so it needs a CPU from roughly 2013 or
later.

### Web

With the Emscripten SDK activated (`source <emsdk>/emsdk_env.sh`, which sets
`EMSDK`):

```
cmake --preset web-release
cmake --build --preset web-release
python3 -m http.server -d build/web-release 8000
```

Then open <http://localhost:8000/dice_game.html>. The game needs a browser
with WebGL 2. On the first build, Emscripten downloads its GLFW port
(`contrib.glfw3`) into its cache.

The page template is `assets/app_settings/emscripten/shell.emscripten.html`,
and `assets/app_settings/icon.png` is the favicon and the native window icon.
The canvas fills the window and renders at the display's pixel density.

### Deploying (GitHub Pages)

`.github/workflows/deploy.yml` builds `web-release` on every push to `main`,
runs its tests under node, and publishes the page with GitHub Pages
(`dice_game.html` becomes `index.html`). Enable it once under Settings ->
Pages -> Build and deployment -> Source: GitHub Actions; it can also be run by
hand from the Actions tab. `.github/workflows/ci.yml` runs every test suite
natively and in WebAssembly on each push and pull request, and checks that
both give identical results. Both install emsdk 6.0.12 (cached) through
`.github/actions/setup-emsdk`.

## Command line

```
dice_cli play  [--seed S] [--target X] [--dice LIST] [--p0 NAME] [--p1 NAME] [--interactive]
dice_cli stats [--seed S] [--target X] [--dice LIST] [--p0 NAME] [--p1 NAME] [--games N]
dice_cli sim   [--seed S] [--rolls N] [--dice LIST] [--chain] [--verbose]   (in every build with Jolt: not cli/web-cli)
```

`NAME` is `human` or a registered bot (`greedy`, `random`, `running-mean`), and
`--interactive` makes player 0 human. `LIST` is the dice on the table, such as
`d6,d20,d4` (2 to 6 dice; the default is a red and a blue d6). `play` prints one line per turn,
`stats` checks the value distributions and win rates over many games, and
`sim` runs physics rolls and prints a combined trajectory hash: thrown from
the hand, or with `--chain` the way the game rolls (each roll kicks the dice
from where the last one left them). Under
Emscripten, run them as `node build/web-cli/dice_cli.js ...`.

## Tests

`ctest --test-dir build/<preset>` runs whichever tests the preset builds:

- `core_tests`: RNG golden values, distribution checks, the match state machine and win rules.
- `sim_tests`: the shapes (convex, planar faces, values and opposite sums), their symmetry groups and label assignment, settling, flat landings and no tunneling over many throws of every shape, the magic hop, deterministic replay.
- `app_tests`: whole matches through `GameFlow`. They check that it matches the bare rules engine and that the dice show the scored values, plus pacing, guards and frame-rate independence.
- `gfx_tests`: die meshes (watertight, wound outward, labels inside their faces), camera fit, label atlas, light frustum. These build with the GUI presets, or any preset with `-DDICE_BUILD_GFX=ON`.

### Cross-platform determinism

The same seed must give the same results natively and in WebAssembly:

```
# Game outcomes (core only)
build/cli/dice_cli stats --seed 7 --games 20000 > native.txt
node build/web-cli/dice_cli.js stats --seed 7 --games 20000 > web.txt
cmp native.txt web.txt

# Physics trajectories (also with --chain, as the game rolls)
build/sim/dice_cli sim --rolls 3000 | tail -1
node build/web-sim/dice_cli.js sim --rolls 3000 | tail -1   # same hash
```

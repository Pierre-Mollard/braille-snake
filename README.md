<p align="center">
  <img src="docs/icon.png" alt="braille-snake icon" width="160">
</p>

<h1 align="center">braille-snake</h1>

<p align="center">
  <b>Snake in the terminal, drawn with braille characters, and small enough to play in the tmux status bar.</b>
</p>

<p align="center">
  <img alt="Version 0.2.0" src="https://img.shields.io/badge/version-0.2.0-2f9e44?style=flat-square">
  <img alt="Written in C" src="https://img.shields.io/badge/written%20in-C-3b5bdb?style=flat-square&logo=c&logoColor=white">
  <a href="#license"><img alt="License: MIT OR Apache-2.0" src="https://img.shields.io/badge/license-MIT%20%2F%20Apache--2.0-2b47b5?style=flat-square"></a>
</p>

<p align="center">
  <a href="#install">Install</a> ·
  <a href="#play">Play</a> ·
  <a href="#options">Options</a> ·
  <a href="#play-in-tmux">Play in tmux</a> ·
  <a href="#development">Development</a>
</p>

<p align="center">
  <img src="demos/gifs/demo.gif" alt="A game of braille-snake in a terminal, with the score, speed and time around the board" width="600">
</p>

A braille character is a grid of 2 × 4 dots, so each terminal cell holds 8 cells
of the game. A single line of text is enough for a playable board. The idea
comes from [URL Snake](https://urlsnake.com/), which is played in the browser's
address bar.

The game is written in C and uses no library beyond the standard ones.

## Install

You need a C compiler, CMake 3.28.3 or later, and a terminal font with braille
characters.

```bash
git clone https://github.com/Pierre-Mollard/braille-snake.git
cd braille-snake
cmake -B build
cmake --build build
cmake --install build --prefix ~/.local
```

This installs `~/.local/bin/braille-snake`. To try the game without installing
it, run `./build/braille-snake`.

## Play

```bash
braille-snake
```

| Key | Action |
| --- | --- |
| Arrows or `h` `j` `k` `l` | Move |
| `r` | Restart, once the game is over |
| `q`, `x` or `Esc` | Quit |

Eat the dots to grow and score. The edges wrap around: only your own tail can
kill you. The game speeds up every 5 points, from one move every 100 ms to one
every 40 ms.

## Options

| Option | Effect | Default |
| --- | --- | --- |
| `-c <n>` | Width, in columns (10 to 1000) | 80 |
| `-l <n>` | Height, in lines (6 to 1000, 5 of them for the border and texts) | 30 |
| `-f <n>` | Food on the board at the same time, 1 to 10 | 3 |
| `-m <n>` | Multiplier for the score and the growth, 1 to 1000 | 1 |
| `-g` | God mode: hitting your tail doesn't end the game | off |
| `-s` | Simple border, in plain ASCII | off |
| `-o` | One-line mode (22 columns or more); with `-s`, only the board is shown | off |
| `-h` | Show the help and the version | |

In a terminal smaller than the default size, the board shrinks to fit.

The options `-t`, `-a` and `-k` are for [tmux](#play-in-tmux).

A small board with a lot of food and fast growth:

```bash
braille-snake -c 24 -l 12 -f 10 -m 10
```

![A small board with ten dots of food and a x10 multiplier](demos/gifs/options.gif)

The whole game on one line:

```bash
braille-snake -o -s -c 40
```

![The one-line mode](demos/gifs/one-line.gif)

## Play in tmux

The game can run in the tmux status bar, on top of whatever you are doing:

![The game running in the tmux status bar](demos/gifs/tmux.gif)

1. [Install](#install) the game in `~/.local/bin`, where the configurations
   below look for it.
2. Pick one of the three configurations and load it from your `~/.tmux.conf`,
   with the path of your clone:

   ```tmux
   source-file ~/braille-snake/tmux-setup/tmux-optmized.conf
   ```

3. Reload tmux with `tmux source-file ~/.tmux.conf`.

Press the tmux prefix then `b` to start, the arrows to move, `r` to restart, and
`q` or `Esc` to quit.

> [!NOTE]
> These files are examples. They bind prefix `b`, and replace `status-right`
> while you play. Quitting sets it to the text `refresh`, not to what you had:
> put your own `status-right` and `status-right-length` in the `q` and `Escape`
> bindings.

### Which configuration

| File | The snake moves | Display | Good to know |
| --- | --- | --- | --- |
| [`tmux-optmized.conf`](tmux-setup/tmux-optmized.conf) | By itself, as in the terminal | Fast | The game runs a `tmux` command at every move, so it must be allowed to start processes |
| [`tmux-hybrid.conf`](tmux-setup/tmux-hybrid.conf) | Only when you press a key | Fast | Easier, with no time pressure |
| [`tmux-regular.conf`](tmux-setup/tmux-regular.conf) | Only when you press a key | Up to 1 s late | Uses only tmux's own refresh, and sets `status-interval` to 1 |

### How it works

`braille-snake -t init` starts a server that holds the game. The key bindings
then talk to it through a Unix socket, with one short command each:

| Command | Effect |
| --- | --- |
| `-t init` | Start the server |
| `-t up`, `down`, `left`, `right` | Turn the snake |
| `-t render` | Print the board |
| `-t restart` | Start a new game |
| `-t quit` | Stop the server |

Options for `-t init`, to write your own configuration:

| Option | Effect |
| --- | --- |
| `-c <n>` | Width of the board. Put it after `-t`, which resets it to 6 |
| `-a` | Write the board to the tmux option `@snake_render` at every move |
| `-k 1` | Move the snake only when the board is rendered |
| `-k 2` | Move the snake only when a direction is sent |
| `-k 3` | Both of the above |

Each user can run one server at a time. Its socket and its lock file are in
`/tmp/braille-snake-UID`, a folder that only this user can open.

## Development

A debug build, with the address sanitizer:

```bash
cmake -S . -B build-debug \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
  -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
cmake --build build-debug
```

`TestCharList`, in the build folder, prints every braille character the game can
draw: use it to check your terminal font.

| File | Content |
| --- | --- |
| `src/game.c` | The rules, with no display |
| `src/mode-tty.c` | The game in the terminal |
| `src/mode-tmux.c` | The tmux server and its commands |
| `src/char-encoder.c` | From dots to braille characters, in UTF-8 |
| `src/double-buffer.c` | Redraws only what changed on screen |

The version is set in `project()`, in `CMakeLists.txt`.

## Author

Pierre Mollard

## License

Licensed under either of [Apache License, Version 2.0](LICENSE-APACHE) or
[MIT license](LICENSE-MIT) at your option.

Unless you explicitly state otherwise, any contribution intentionally submitted
for inclusion in braille-snake by you, as defined in the Apache-2.0 license,
shall be dual licensed as above, without any additional terms or conditions.

# Rook

Rook is a native Luau editor for Linux. It is written in C and uses GTK 3 and GtkSourceView 4.

## Build on Linux Mint, Ubuntu or Debian

Install the build dependencies:

```sh
sudo apt install git cmake ninja-build build-essential pkg-config libgtk-3-dev libgtksourceview-4-dev
```

Download the source and build it:

```sh
git clone https://github.com/filipek805/rook-luau-editor.git
cd rook-luau-editor
./build.sh
```

`build.sh` uses Ninja when it is installed. CMake falls back to its default generator when Ninja is not available.

Run Rook:

```sh
./build/rook
```

Run the tests:

```sh
ctest --test-dir build --output-on-failure
```

## Install for your user

The default install prefix is `~/.local`:

```sh
cmake --install build
```

Make sure `~/.local/bin` is on your `PATH`, then start the editor with:

```sh
rook
```

The stylesheet and Luau language definition are installed under `~/.local/share/rook`. The editor also finds these files when launched directly from the source checkout.

## Optional Luau compiler

Rook can call `luau-compile` for compiler-backed checks. Install or build the Luau compiler separately and make sure `luau-compile` is available on your `PATH`. Press **F5** to check the current buffer.

When `luau-compile` is unavailable, Rook uses its built-in structural checker. That fallback checks delimiters and string/comment boundaries; it is not a full Luau parser or compiler.

## Build without the helper script

CMake can be used directly. With Ninja:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build --parallel
```

Without Ninja, omit `-G Ninja` and CMake will use the default generator:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build --parallel
```

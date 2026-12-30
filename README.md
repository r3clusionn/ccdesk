# CCDesk

A native desktop app for [Claude Code](https://claude.com/claude-code) on Linux and Windows. It runs the normal `claude` program and shows your chats in one window. Written in C++ with Dear ImGui, no browser inside.

![CCDesk with a chat, a code change and a chart](data/screenshot.png)

This is an unofficial project. It is not made or supported by Anthropic.

## Features

- Several chats at once, with diffs, math, charts, images and 3D models
- One to five Claude accounts, with the 5-hour and weekly usage of each
- When a limit is hit: wait, or carry on in a fresh chat or on another account
- Subagents report back before a usage limit cuts them off
- Files Claude sends you show in the chat; pictures copy with one click
- Task board, prompt library, search through all your chats
- Undo for file changes, git and pull requests
- Use the CCDesk on your PC from another computer; files you open there come to you

## Install

You need [Claude Code](https://code.claude.com/docs/en/setup) and a Claude account. On Windows also [Git for Windows](https://git-scm.com/download/win).

Download the file for your system from [Releases](../../releases), unpack it anywhere and start `ccdesk`. It updates itself.

- **Windows 10 and 11:** the app isn't signed, so Windows may warn the first time. Click *More info*, then *Run anyway*.
- **Linux:** made on Ubuntu 24.04, so it needs glibc 2.39 or newer, and X11 or XWayland.

Add more accounts in Settings > Accounts. Each one keeps its own login; your settings, skills and chats are shared between them.

## Build

Linux, with GCC 15 or Clang 19 (or newer), Meson, and the headers of FreeType, ALSA, EGL, GLES and X11:

```sh
meson setup build
ninja -C build
sudo meson install -C build
```

Windows, from Linux with [llvm-mingw](https://github.com/mstorsjo/llvm-mingw):

```sh
TC=/path/to/llvm-mingw win/build.sh
```

## License

[GPL-3.0](LICENSE). The libraries in `third_party/` and the fonts in `assets/` keep their own licenses.

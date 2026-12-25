<p align="center"><img src="site/preview.png" alt="Hindcut: It already happened. Keep it." width="760"></p>

# Hindcut

Hindcut keeps the last 30 seconds of your game. Press one key and they are a clip, ready to trim and paste in Discord.

Free, for Windows. No ads in the app, no cloud: your clips are normal video files on your own PC.

**[Website](https://hindcut.org)** | **[Download](../../releases/latest)** | **[Privacy](PRIVACY.md)**

![The Hindcut window with a list of clips](docs/clips.png)

## What it does

- **Save:** a hotkey (Alt+F10 at first, you can change it) saves the last 15, 30, 60 or 120 seconds.
- **Trim:** drag two handles, and the preview loops the part you keep.
- **Share:** "Copy for Discord" makes a copy under Discord's free 20 MB limit. Press Ctrl+V in any chat.
- **Vertical:** make a tall copy for TikTok or Shorts. Drag a frame over the part you want.
- **Sound:** only the game, or everything you hear. The microphone is off until you turn it on. When you share, you can make the game and your voice louder or quieter.
- **Second hotkey:** optional. Saves the last 2 minutes, whatever your normal clip length is.
- **Favourites:** star your best clips and find them with one click.
- **Name tag:** optional. Puts your name and a small hindcut.org line on clips you share.
- **Light on your PC:** video is made by the graphics card (NVIDIA, AMD or Intel), only compressed video is kept in memory, and by default it only records while a fullscreen game is open.

| Trim | Settings |
|---|---|
| ![Trimming a clip](docs/trim.png) | ![Settings](docs/settings.png) |

The games in the pictures are made up.

## Install

1. Download `Hindcut.Setup.exe` from [Releases](../../releases/latest) and run it. It does not need administrator rights.
2. Windows may warn you, because the installer is not signed yet. Choose **More info**, then **Run anyway**.
3. Log in with Discord. Hindcut reads your name and picture, never your password.

You need Windows 11, or Windows 10 with the [WebView2 Runtime](https://developer.microsoft.com/microsoft-edge/webview2/). Clips are saved in `Videos\Hindcut`.

## Good to know

- **Early version.** So far it has been tested on two PCs, one with an NVIDIA RTX card and one with an AMD Radeon card. Intel graphics and Windows 10 still need testing. Reports are very welcome.
- **FPS impact:** in one quick test in CS:GO (RX 6600, i5-12400F) we got 340 FPS without Hindcut and 337 with it. Other games and PCs can differ.
- **New in 0.14:** the saved note, vertical clips, separate volumes, the second hotkey and favourites still need testing on real PCs.
- **Games in a window** are not detected by themselves. Choose **Always** in Settings.
- **Anti-cheat:** Hindcut uses the normal Windows screen capture. It does not inject into games or read their memory. We cannot promise how any anti-cheat reacts.
- **Something went wrong?** The log is in `%LOCALAPPDATA%\Hindcut\log.txt`. It can contain game and window names, so read it before you share it.

## Build it yourself

Hindcut is C++20 and is built on Linux (or WSL) for Windows. On Ubuntu 24.04:

```sh
sudo apt-get install g++ ffmpeg g++-mingw-w64-x86-64-posix nsis
tests/run.sh   # automatic tests
./build.sh     # makes out/Hindcut.exe and out/Hindcut Setup.exe
```

To run it without installing, put `Hindcut.exe`, `third_party/WebView2Loader.dll` and the `ui` folder next to each other.

| Folder | What is in it |
|---|---|
| `recorder` | The app: capture, encoder, sound, clips, export, login |
| `ui` | The window, one HTML page |
| `tests` | Automatic tests for the parts that do not need Windows |
| `installer` | The installer script and third-party notices |
| `site` | The website |
| `tools` | Scripts that draw the icons and make `webview_api.h` |

If you change the app and share it, use your own Discord application: set `DISCORD_ID` in `recorder/main.cpp` and add the redirect `http://127.0.0.1:47823/callback` in Discord's developer portal.

## Licence

Copyright (c) 2026 Hindcut. All rights reserved, see [LICENSE](LICENSE). Parts made by others keep their own licences, see [THIRD-PARTY.txt](installer/THIRD-PARTY.txt).

Hindcut is not affiliated with Discord, Microsoft or any game.

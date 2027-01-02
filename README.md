<p align="center"><img src="linux/bloodflow.png" width="160" alt="Bloodflow's icon: a blue drop with a play sign"></p>

<h1 align="center">Bloodflow</h1>

> **This project started from someone else's work.** Bloodflow is a modified version of [Bloodym](https://github.com/gusquadri/bloodym), the YouTube Music player by Gustavo Quadri. DailyXplorer took it over to play Deezer instead. The original interface, core and most of the audio engine are Gustavo Quadri's.
>
> **The design has been redone since.** Colors, fonts, icons, buttons and the app icon are new, and the player bar now stands beside a sidebar as tall as the window. The pages and the shortcuts are still Bloodym's.

**Deezer without the browser.** A fast native player for Mac, Windows and Linux, with a desktop window, a terminal interface and its own audio engine.

![Bloodflow's home page, playing Get Lucky](docs/images/home.webp)

- **Fast.** The app is one native program. A skip silences the old song at once, and a jump inside a song asks only for the part it plays.
- **An audio engine that keeps playing.** It rides out dropped connections and lost speakers, and carries on from where you last heard it.
- **Your music, as you left it.** Sign in to get your own home page, Flow and its moods, playlists, albums and loved songs, in the quality your plan allows, up to FLAC.
- **A menu on every song.** Three dots or a right click play it next, queue it, start a mix, like it, and add it to one of your playlists or take it out.
- **Lyrics that follow the song**, in the side drawer or on a full Now Playing page.
- **Built for the keyboard.** `⌘K` finds any song, playlist or command.
- **At home on your system.** Media keys and the song controls of macOS and Windows work, and your session stays in the Keychain, the Windows Credential Manager or your Linux keyring.
- **Small.** The Mac download is 4.9 MB, and the Windows and Linux ones are 6.3 MB each, with both players in them. No Electron, and no web page behind the player.

| Now Playing | A playlist and a song's menu |
| --- | --- |
| ![Now Playing page with the songs that come next](docs/images/stage.webp) | ![Playlist with a song's menu open](docs/images/playlist.webp) |

The account and its playlists in these pictures are made up. The songs come from Deezer's charts, and their covers belong to their owners.

## What you hear

| | |
| --- | --- |
| Guest | The home page, search, charts and Deezer's own 30-second previews |
| Deezer Free | Your library, and 30-second previews |
| A paid plan | Whole songs, in the best quality your plan includes |

Bloodflow only plays. It saves no songs, and it never asks for a better quality than your plan includes. Songs played with a paid plan are reported to Deezer, so they count in your history.

## Speed

Measured in a Linux cloud machine with 4 cores at 2.1 GHz and no graphics card, with sample data:

| | |
| --- | --- |
| Start the app, draw the home page in software and save a picture of it | 0.6 s |
| Start the terminal player, load a session and draw it | 28 ms |
| First sound of a song, from a server 40 ms away | 45 ms |
| Engine stopped after a skip or stop | 0.6 ms |
| Jump to another part of an MP3 / a FLAC, from the same server | 60 ms / 0.5 s |

Deezer's response time and the delay of your speakers come on top. A computer with a graphics card draws much faster. `scripts/perf-desktop` measures the same on a Mac.

## The audio engine

Bloodflow does not hand playback to a browser or a media player. Its engine is about 2,000 lines of C: FFmpeg decodes, and everything around it is written for streaming music.

- **Plays early, then reads ahead.** Sound starts while the song is still arriving. After that it keeps up to 2 MB ready.
- **Looks up the next song early**, so its address is ready when this one ends.
- **Survives a bad network.** A lost connection resumes at the exact byte with growing pauses between tries, while the music already loaded keeps playing.
- **Survives a lost speaker.** If the sound output fails, it opens the output again and replays from the last moment you heard.
- **Never waits for the network to obey.** Pause, skip and seek interrupt whatever it is doing.
- **Keeps honest time.** The clock subtracts the delay of your sound device, so lyrics match what you hear.

It plays straight to AudioToolbox on the Mac, WASAPI on Windows, and PulseAudio or PipeWire on Linux. The tests break streams, stall servers and take sound devices away on purpose.

## Install

**Mac** (Apple Silicon, macOS 15 or later): download `Bloodflow.dmg` from the [latest release](https://github.com/DailyXplorer/Bloodflow/releases/latest), open it and drag Bloodflow to Applications.

These builds are not signed with an Apple developer certificate, so macOS stops the first start. Open **System Settings → Privacy & Security**, scroll down and choose **Open Anyway**. You need to do this once: later versions install themselves.

**Windows** (64-bit Windows 10 version 1809 or later, or Windows 11): download `Bloodflow-setup.exe` from the [latest release](https://github.com/DailyXplorer/Bloodflow/releases/latest) and open it. It installs for you alone and asks for no administrator password.

These builds are not signed with a paid certificate, so Windows may say **Windows protected your PC**. Choose **More info**, then **Run anyway**. You need to do this once: later versions install themselves. On some Windows 11 PCs, **Smart App Control** blocks the setup instead and [allows no exception for one app](https://support.microsoft.com/en-us/windows/security/threat-malware-protection/smart-app-control-frequently-asked-questions): there, Bloodflow has to wait for a signed build. Once installed, Bloodflow is in the Start menu, and `bloodflow` in a new terminal starts the terminal version. Remove it under **Settings → Apps**, which also forgets your Deezer session.

**Linux** (Ubuntu 24.04 or later, Debian 13 or later): download the file for your processor from the [latest release](https://github.com/DailyXplorer/Bloodflow/releases/latest), `Bloodflow-amd64.deb` for Intel and AMD with AVX2 or `Bloodflow-arm64.deb` for Armv8.2 with dot product, such as a Raspberry Pi 5. Then install it:

```sh
sudo apt install ./Bloodflow-*.deb
```

Bloodflow is then in your applications menu, and `bloodflow` starts the terminal version. On other systems, build it from source as described below.

### Updates

The desktop app keeps itself up to date, and the terminal version that came with it. It asks GitHub for a newer version when it opens and every hour after that, downloads it in the background and installs it when you quit, so the music never stops for it. **Restart to update**, above your account, installs it at once. On Linux an installation needs your password, so there it waits for that button.

Before it replaces anything, the app checks that the new version was signed with Bloodflow's own key. The request to GitHub says nothing about you or your music.

Versions up to 0.2.0 only open the download page, so install the one after that by hand, once.

## Build from source

Bloodflow is written in [Blood](https://blood-lang.org) `0.0.25`.

### Mac

Install Blood, the Xcode Command Line Tools and FFmpeg (`brew install ffmpeg`), then:

```sh
blood build gui.main --opt 3 -o out/bloodflow-gui && ./out/bloodflow-gui
blood build bloodflow.main --opt 3 -o out/bloodflow && ./out/bloodflow
```

The first line is the desktop app, the second the terminal one. Signing in needs the packaged app: `scripts/package-macos` builds it as `out/Bloodflow.dmg`.

### Windows

Install [Blood](https://github.com/anomalyco/blood/blob/v0.0.25/docs/windows-bootstrap.md#install-it), LLVM, the Visual Studio Build Tools with the C++ workload, [MSYS2](https://www.msys2.org) and [Git](https://git-scm.com). Build FFmpeg once, in an MSYS2 window started with `MSYS2_PATH_TYPE=inherit`:

```sh
pacman -S --needed diffutils make nasm
scripts/ffmpeg
```

Then, in Git Bash:

```sh
export PATH="$PWD/out/ffmpeg/bin:$PATH"
blood build gui.main --opt 3 -o out/bloodflow-gui.exe && ./out/bloodflow-gui.exe
blood build bloodflow.main --opt 3 -o out/bloodflow.exe && ./out/bloodflow.exe
```

Signing in needs the packaged app: with [Inno Setup](https://jrsoftware.org/isinfo.php) 6.3 or later and Python 3, `scripts/package-windows` builds it as `out/Bloodflow-setup.exe`.

### Linux

The dev container has everything needed:

```sh
devcontainer up --workspace-folder .
devcontainer exec --workspace-folder . blood build gui.main --opt 3 -o out/bloodflow-gui
devcontainer exec --workspace-folder . ./out/bloodflow-gui
```

Use `bloodflow.main` and `out/bloodflow` for the terminal version.

Signing in needs `bloodflow-signin` next to the desktop app, and a desktop session with a keyring, so run the app outside the container:

```sh
sudo apt install python3-gi gir1.2-gtk-3.0 gir1.2-webkit2-4.1 gir1.2-secret-1
install -m 755 linux/bloodflow-signin out/
./out/bloodflow-gui
```

The package names are for Ubuntu and Debian. The session is kept in your keyring. Without `bloodflow-signin` the app opens as a guest.

### Try it offline

`--demo fixtures` opens either interface with sample data. `./out/bloodflow --search "clair de lune"` prints search results and exits.

## Keys

In the desktop app, `⌘` on a Mac is `Ctrl` on Windows and Linux:

| Key | Action |
| --- | --- |
| `⌘K` / `⌘L` | Command palette / search |
| `⌘1` / `⌘2` | Home / Liked Songs |
| `⌘[` / `⌘]` | Back / forward |
| `⌘←` / `⌘→` | Previous / next track |
| `⌘↑` / `⌘↓` | Volume ±5% |
| `I` | Now Playing page |
| `Q` / `L` | Queue / lyrics drawer |

`Space`, `N`, `P`, `S`, `R`, `M`, `F` and `B` work as in the terminal:

| Key | Action |
| --- | --- |
| `Ctrl+K` | Command palette |
| `/` | Search Deezer |
| `j` / `k` or `↑` / `↓` | Move selection |
| `Enter` | Play the selected track, or open the selected playlist, album or artist |
| `Esc` | Close the search box or palette, or go back to Home |
| `Space` | Play / pause |
| `n` / `p` | Next / previous track |
| `←` / `→` | Seek ±5s |
| `+` / `-` / `m` | Volume ±5% / mute |
| `s` / `r` | Shuffle / repeat |
| `f` / `F` | Like current / selected track |
| `a` / `A` | Add selected track to the end of the queue / play it next |
| `1` / `3` | Home / Liked |
| `P` / `Q` / `L` | Now Playing / Queue / Lyrics drawer |
| `b` | Open or close the sidebar |
| `q` | Quit |

## Contributing

Run these before opening a pull request:

```sh
scripts/quality
blood test
```

`scripts/test-macos` and `scripts/test-windows` test what only a Mac or a Windows PC can, `scripts/perf` measures speed, and `scripts/live-check` searches Deezer and plays a preview of a real song without sound. `./out/bloodflow-gui --shot out/shots` saves pictures of the main screens.

- [Architecture](docs/architecture.md): how the packages fit together
- [Releasing](docs/releasing.md): how a release is made

## Thanks

- [Bloodym](https://github.com/gusquadri/bloodym) by Gustavo Quadri, the YouTube Music player Bloodflow started from. The interface, the core and most of the audio engine are Bloodym's work.
- [Astryx](https://astryx.atmeta.com/), the open-source design system whose colors, corner sizes and button shapes the new design follows, and [Phosphor](https://phosphoricons.com), which drew the icons. Bloodflow is not affiliated with either.
- [OpenDeezer](https://github.com/Cycl0o0/OpenDeezer), an open-source Deezer app that showed how Deezer's private interfaces behave. Bloodflow contains none of its code.

## License

[MIT](LICENSE), like Bloodym. Parts by others are listed in [THIRD-PARTY.md](THIRD-PARTY.md). To report a security problem, see [SECURITY.md](SECURITY.md).

## Not affiliated with Deezer

Bloodflow is an independent project. It is not made, endorsed or supported by Deezer, and Deezer is a trademark of Deezer S.A. It uses Deezer's private interfaces, which can change or stop working at any time. Playing through an unofficial app is likely against Deezer's terms of use, and Deezer may limit or close an account that does. Use it at your own risk, with your own account.

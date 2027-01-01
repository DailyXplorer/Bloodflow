# Architecture

Bloodflow is six Blood packages. Both interfaces share the same core, so they behave alike and read the same `~/.config/bloodflow`, or `%APPDATA%\bloodflow` on Windows.

- `packages/core` — UI-agnostic state machine, flat `u32`-indexed library, queue/shuffle/repeat, a fuzzy command palette (`Ctrl+K`), and XDG JSON persistence shared by both UIs.
- `packages/deezer` — Zero-DOM streaming JSON (`std.json.Cursor`) Deezer client. `client.blood` holds the requests: the site's own gateway (`/ajax/gw-light.php`) for the home page, channels, Flow, playlists, albums, likes and the songs that follow, and the open API (`api.deezer.com`) for search, charts and previews. `words.blood` asks the site's newer service (`pipe.deezer.com`) for lyrics, with the pass `auth.deezer.com` gives any visitor, so your session is never sent there. `account.blood` keeps the session: it asks for a token once, and renews it once when Deezer calls it stale. `desk.blood` finds the sound of a song, and `stream_queue.blood` runs that for the song to play and the songs ahead. Windows keeps only some of the root certificates it trusts and adds the others when a program asks about them, which Blood's own TLS does not do. So before the first request `roots.blood` asks Windows about the two that Deezer's servers use (`c/roots_windows.c`); if Deezer changes its certificate authority, add the new root there.
- `packages/audio` — In-process C FFI audio engine over FFmpeg (`libavformat`/`libavcodec`/`libswresample`) with native audio sinks for **Linux** (PipeWire/PulseAudio via `libpulse-simple`), **macOS** (Apple Silicon native `AudioToolbox` `AudioQueue`) and **Windows** (WASAPI in shared mode, `sink_windows.c`), plus a headless null sink for tests. `chunk_io.c` fetches a song in parts and opens it as it arrives with `stripe.c`, from any byte and in pieces of any size, so nothing whole is ever written down. `meter.c` splits the sound into five bands every 20 ms and dates each measure with the moment the speakers play it, so the small wave beside the song in the desktop app moves with the music. The wave redraws only 15 times a second to spare the processor, and each reading keeps the loudest measure since the last one, so no beat is lost in between.
- `packages/lanes` — The background workers of both interfaces, one lane each for the home page and radio, search and playlists, the artists, albums and playlists of a desktop search, lyrics, the song to play, the songs ahead, and sound, so a slow request does not hold up the others. Each app provides `Front`: how to wake its screen and whether anyone can see it.
- `packages/app` — Retained-frame `pkg/tui` shell with a graphite/blue palette (`#111112` / `#2694fe`), full-width blue progress vein, collapsible sidebar, Now Playing / Queue / Lyrics drawer, and the same Home sections as the desktop as a list of rows.
- `packages/gui` — Native GPU desktop shell on `pkg/ui` (Vulkan on Linux, Metal on macOS, Direct3D 12 on Windows): the Deezer home page in the app’s own look (every section and item in Deezer’s order, the moods of Flow and the channels included; rows turn by arrows or a sideways swipe), search, playlists, albums, artists, Queue / Lyrics drawer, a full Now Playing view behind the photo in the player bar, command palette. Icons are Phosphor's outlines, drawn by Blood's `svg` package at the exact pixel size, so they look the same everywhere. Covers live in a capped in-memory cache, and workers wake the window through a pipe, or through Blood's own window event on Windows, where a pipe would have to be polled. Windows may stop an app as soon as it has heard that the session ends, so there a second, hidden window makes Windows wait up to 4 seconds while the app closes and saves its settings (`glass_windows.c`). On macOS the window keeps two frame buffers instead of three, and stops drawing the clock while it is covered or hidden, so the graphics driver gives its memory back. The song, its cover and its position also appear in macOS's own Now Playing controls, and in the media controls of Windows (`now_playing_windows.c`), where play, pause, next, previous and seek work. The toolkit draws no title bar itself and leaves it to the desktop. A Wayland desktop that offers none (GNOME, Cinnamon) would show a window without close, minimize or resize, so there the app opens through XWayland; without XWayland it stays on Wayland.

## Account and sound

The bottom of the sidebar is the account section. As a guest it says **Guest** and has a **Sign in** button that opens Deezer's own page in a separate window. When Deezer has signed you in, the helper keeps the one cookie that says so (`arl`) in the Keychain on macOS, in the Credential Manager on Windows and in the desktop's keyring on Linux (`macos/signin.m`, `windows/signin.cpp`, `linux/bloodflow-signin`). On Windows, WebView2 shows the page in private mode; it comes with Windows 11 and is already on most Windows 10 PCs. Where it is missing, the helper offers Microsoft's page to install it. The app never sees your password. Signing in shows your own Deezer home, Flow, playlists, albums and loved songs, and the section then shows your photo and name, with a button that asks before it signs you out. In a family plan, the same section switches between the profiles that may be entered.

While signed in, Liked Songs is your Deezer list and a heart likes or unlikes the song on your account. Hearts given while signed out stay in `library.json` and come back when you sign out. Songs can be added to and taken out of the playlists you own. A song taken out leaves the page at once and comes back in its place if Deezer refuses. When Deezer no longer accepts the session, the app says so and goes on as a guest.

`Desk.resolve` decides what plays:

1. Guests and accounts without a paid plan get Deezer's public 30-second preview, a plain MP3.
2. With a paid plan, the app asks for the song in the formats the account includes, best first: FLAC, MP3 320 kbps, MP3 128 kbps. If Deezer names a stand-in for a song it cannot serve, that one is asked for, up to three in a row.
3. If Deezer serves no whole song, the preview plays, and a message says so.

Whole songs arrive sealed. The key that Deezer's web player uses is not in this repository: `key.blood` reads it from the web player the first time a paid account plays, checks it, and keeps it in the cache folder (`~/Library/Caches/bloodflow`, `%LOCALAPPDATA%\bloodflow\cache` or `~/.cache/bloodflow`). The seal travels to the audio engine as `<song key>.<size>` in `StreamInfo.seal`.

Songs played whole are reported to Deezer with `log.listen`, once each. Nothing is saved or exported.

## Updates

`bloodflow-update` is a small helper beside the app (`macos/update.m`, `windows/update.cpp`, `linux/bloodflow-update`). `packages/gui/updates.blood` runs it and `packages/gui/draw/update.blood` shows each step in the sidebar.

- `check` compares the latest published GitHub release with the running version. It answers `none`, `offer`, `ready` when the new version is downloaded already, or `manual` when the app cannot replace itself: the release has no signed list, the app was built without a key, or it sits somewhere it cannot change. `manual` turns the button into a link to the release page.
- `fetch` downloads the new version to the cache folder. The app starts it by itself after an `offer`.
- `finish` installs the downloaded version when the app quits, and `install` does it at once and opens the app again.

Each release carries `Bloodflow-update.txt`: the version, the SHA-256 of every package, and an ECDSA P-256 signature of those lines. The helper holds the public key (`assets/update-key`) and refuses a list with another signature or for another version, a package with another checksum, and a version that is not newer. It checks again before it installs.

- **macOS**: the helper swaps the app in one step, so there is always a whole one. The new app must also have an intact signature and the same identifier, and come from the same signer if the running app has a Developer ID.
- **Windows**: the helper starts the new `Bloodflow-setup.exe` without a window. The setup unpacks the new version beside the old one, waits until the app has closed, then exchanges their folders, or leaves the old version as it was if anything goes wrong. Nothing is installed while the terminal version is open or Windows shuts down.
- **Linux**: `install` starts itself again through `pkexec`, which asks for the password. That half runs as the administrator, so it copies the package where only the administrator can write, checks it again there, and hands it to `apt-get`. There is no `finish`: a password window after quitting would be a surprise.

A copy without the helper, such as one run from source, shows no update button.

## When Deezer changes something

`.github/workflows/playback.yml` runs `scripts/live-check` once a week, and whenever you start it by hand: as a guest it loads the home page, searches, plays a preview, asks what follows, and looks for the player key. It ends with `0` when all is well, `1` when something broke, and `3` when Deezer refused or could not be reached, which shows as a warning on the run. It needs no account, so whole songs are only checked by your own ears. The request details live in `packages/deezer/client.blood` and the readers in `packages/deezer/parse.blood` and `home.blood`. Readers skip malformed items and keep valid ones. When a reader detects an incompatible response, it reports `Changed` with the affected feature. Recognized empty responses stay empty.

## Fonts

Fonts are read from `assets/fonts` next to the working directory or the binary's parent. `BLOODFLOW_FONTS` overrides that. `scripts/fonts.py` makes them from the variable fonts of Hubot Sans and Libre Franklin: fixed weights, wider spaces, Libre Franklin's plain figures in the text font, and figures of one width for clocks.

# Third-party software

Bloodflow's own code is under the [MIT license](LICENSE). It started from [Bloodym](https://github.com/gusquadri/bloodym), copyright Gustavo Quadri, under the same license and named in it. The app also contains the following work by others.

| Part | License | Text |
| --- | --- | --- |
| [Blood](https://github.com/anomalyco/blood) runtime and packages | MIT, with its own notices | `assets/licenses` |
| [FFmpeg](https://ffmpeg.org) 9.1, in every download | LGPL 2.1 or later | `FFmpeg-LGPL.txt` in the app, or in `/usr/share/doc/bloodflow` |
| [WebView2](https://developer.microsoft.com/microsoft-edge/webview2) loader, in the Windows download only | BSD 3-Clause | `licenses/WebView2-LICENSE.txt` in the app |
| Microsoft Visual C++ runtime (`vcruntime140.dll`), in the Windows download only | Visual Studio distributable code | [Microsoft's terms](https://visualstudio.microsoft.com/license-terms/) |
| [wgpu-native](https://github.com/gfx-rs/wgpu-native), in the Linux download only | MIT or Apache 2.0 | `linux/wgpu-native-LICENSE.txt` |
| [Hubot Sans](https://github.com/github/hubot-sans) font, modified | SIL Open Font License 1.1 | `assets/fonts/HubotSans-OFL.txt` |
| [Libre Franklin](https://github.com/googlefonts/Libre-Franklin) font, modified | SIL Open Font License 1.1 | `assets/fonts/LibreFranklin-OFL.txt` |
| [Phosphor](https://github.com/phosphor-icons/core) icons | MIT | `assets/licenses/Phosphor-LICENSE.txt` |

## Fonts

The files in `assets/fonts` are modified versions, made with `scripts/fonts.py` and still under the SIL Open Font License 1.1. They carry their own names, Bloodflow Text, Bloodflow Title and Bloodflow Digits, because that license reserves the name of Hubot Sans. Bloodflow Text has the letters of Hubot Sans and the figures of Libre Franklin.

## FFmpeg

The Mac app uses FFmpeg as four separate libraries in `Bloodflow.app/Contents/Frameworks`. The Linux package keeps the same four in `/usr/lib/bloodflow/lib`, and the Windows app in its `bin` folder. The source code is attached to every release next to the downloads, and `scripts/ffmpeg` is the exact script that builds it. The Mac and Linux builds use it unmodified. For Windows, that script changes one line of `libavformat/tls_schannel.c`, so that songs still play where Windows cannot find out whether a certificate was revoked. You may replace these libraries with your own build; on a Mac, sign the app again afterwards with `codesign --force --deep --sign - Bloodflow.app`.

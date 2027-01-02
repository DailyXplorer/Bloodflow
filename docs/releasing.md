# Releasing

On GitHub, open **Actions → Release → Run workflow**, type the version number and start it. It has two to four numbers, none above 65535, which is as far as Windows counts. Pushing a tag such as `v0.2.0` does the same. `.github/workflows/release.yml` builds `Bloodflow.dmg` on a GitHub Mac, `Bloodflow-setup.exe` on a GitHub Windows machine and a `.deb` for each kind of Linux computer, and attaches them to a draft GitHub release, with checksums, the signed list that lets installed apps update themselves, and the FFmpeg source code, which its license asks for.

```sh
git tag v0.2.0
git push origin v0.2.0
```

Before tagging, run `scripts/live-check`, then sign in and play a few whole songs, because no automatic check does that.

Only people who can write to the repository see the draft. Download the files, try them, edit the notes, then publish:

```sh
gh release edit v0.2.0 --draft=false
```

If the draft came from **Run workflow**, publishing it makes the tag, which starts the workflow once more. It sees that the release is published and stops there.

Publishing is what sends the new version to everyone who has the app, if the repository is public: their apps download it within the hour and install it when they quit. So try the files first. The release must be the latest one, not a pre-release. If a published version turns out to be broken, publish a higher one: apps never go back to a lower number.

## The update key

Installed apps only accept a version signed with the project's own key. Make it once, on a Mac:

```sh
scripts/make-update-key
```

It puts the private key in the GitHub secret `UPDATE_KEY`, keeps a copy in your Keychain as **Bloodflow update key**, and writes the public half to `assets/update-key`, which belongs in the repository. The `sign` job of the release workflow then signs the list of files. Without the secret it warns, and apps only open the release page.

Never commit the private key, and never replace it: installed apps trust no other, so everyone would have to install the next version by hand. If GitHub loses it, put your copy back:

```sh
security find-generic-password -s "Bloodflow update key" -w | base64 --decode | gh secret set UPDATE_KEY
```

Anyone who can change the workflows of this repository can have a version signed, so protect the GitHub account with two-factor authentication.

## Windows

`scripts/package-windows` tests the Windows parts, builds both apps and the two helpers with the version number in them, checks that every library they need is packed or comes with Windows, and makes the setup with Inno Setup from `windows/bloodflow.iss`. `scripts/test-setup-windows` then installs it, draws the home page, presses keys in the terminal app, checks that both apps have Windows add a root certificate that is missing, updates it in place, and removes it again. It also serves a made-up newer version on the machine itself, and checks that the app downloads it alone, installs it on closing and on restart, and survives an update that fails halfway. If GitHub refuses the machine that runs it, for example because it asked too often, the test says so and goes on without looking for updates.

The setup is not signed, so Windows asks each person to choose **More info → Run anyway**, and blocks the setup outright where **Smart App Control** is on, as it can be on Windows 11. A certificate puts your name on the setup and lets it run under Smart App Control. The first warning only goes away [once Windows has seen the setup often enough](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/smartscreen-reputation). To sign, sign every program and library in `out/windows/bin` before Inno Setup runs, and let Inno Setup sign the setup and its uninstaller itself with [`SignTool`](https://jrsoftware.org/ishelp/topic_setup_signtool.htm).

## With or without an Apple certificate

Without a certificate, the Mac app is signed for no one in particular. macOS asks each person to allow it once, in **System Settings → Privacy & Security**. Updates work all the same. macOS may ask once for the password of the Keychain after an update that changed the sign-in helper.

With a paid Apple developer account, the same workflow signs the app and has Apple notarize it, so macOS opens it without asking. Add these under **Settings → Secrets and variables → Actions**:

| Secret | Value |
| --- | --- |
| `MACOS_CERTIFICATE` | The Developer ID Application certificate with its private key, exported from Keychain Access as a `.p12` file and encoded with `base64 -i certificate.p12` |
| `MACOS_CERTIFICATE_PASSWORD` | The password chosen for that export |
| `NOTARY_KEY` | The full text of the App Store Connect API key, `AuthKey_<key id>.p8` |
| `NOTARY_KEY_ID` | The key ID in that file name |
| `NOTARY_ISSUER` | The issuer ID shown above the keys in App Store Connect |

Never commit any of these. Pull requests from forks cannot read them. Keep the same Developer ID team and bundle identifier, because installed apps refuse an update from another signer. `CODESIGN_IDENTITY="Developer ID Application" scripts/test-update` tries an update with your real signature.

## On your own Mac

```sh
CODESIGN_IDENTITY="Developer ID Application" \
NOTARY_KEY=~/path/to/AuthKey_XXXXXXXXXX.p8 \
NOTARY_ISSUER=xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx \
scripts/package-macos
```

Without `NOTARY_KEY` the image is signed but not notarized. Without `CODESIGN_IDENTITY` it is signed for no one in particular.

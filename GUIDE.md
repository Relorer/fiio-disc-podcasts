# Developer guide

fiio-disc-podcasts targets the FiiO Snowsky Disc on firmware 2.73. The app uses LVGL on a 360 × 360 display and builds for little-endian MIPS with the NaN2008 ABI.

## Build the firmware 2.73 package

From the repository root on Linux or WSL2, with a CMake-compatible host environment, Make, curl, a CA bundle, and the standard shell tools installed:

```sh
env_root=$(mktemp -d)
sh scripts/ci/restore_env.sh "$PWD" "$env_root"
FIO_DISC_PODCASTS_DEPS="$env_root/deps" \
FIO_DISC_PODCASTS_SDK="$env_root/sdk" \
FIO_DISC_PODCASTS_BUILD_DIR="$env_root/appbuild" \
sh scripts/build_v273.sh
```

The restore script downloads the toolchain and dependency snapshots from the build-deps-v1 release, verifies them with sha256sum against ci/SHA256SUMS, caches them in ci/ and extracts them and regenerates the compiler wrappers. The build downloads and verifies the pinned TagLib source and cross-compiles it with the same toolchain as the app.

The packaged app is at `$env_root/appbuild/build/tfcard/apps/fiio-disc-podcasts/`. Follow the [installation instructions](README.md#install-on-firmware-273) to copy it to the player. See [WSL setup](scripts/WSL_SETUP.md) for Windows troubleshooting.

## Source layout

- `app/src/ui.c` handles the podcast library, search, downloads, and playback screens.
- `app/src/backend_net.cpp` handles network requests, feed parsing, subscriptions, and episode downloads.
- `app/src/media_cover.cpp` handles embedded cover art.
- `app/src/radio_ui.c` and `app/src/disc-demo.sh` integrate device connectivity.
- `app/compat/v273/` contains startup code for firmware 2.73.

## Check on the player

1. Install the package and launch Podcasts from the firmware file browser.
2. Connect to Wi-Fi, search by title and RSS URL, and subscribe to a feed.
3. Download an episode and confirm that it appears under `/Podcasts/` on the card.
4. Check playback, pause, seeking, and volume on the device.
5. Exit and reopen the app. Check that the library and playback position persist.

## Publish a release

Push a version tag matching `v*` to GitHub. The Build workflow packages the app and attaches `fiio-disc-podcasts.zip` to the release after a successful build.

### Wi-Fi updates on firmware 2.73

Install the first update-capable ZIP manually. Tap the vertical version on the right of the library, select a release and tap Install. Close and reopen Podcasts when installation finishes. Keep the card inserted and allow room for both the new executable and a backup.

Use stable tags such as `v1.0.3`. CI embeds the tag and uploads `podcasts-fw273-v1.bin` alongside the ZIP. The device reads public GitHub releases over HTTPS and checks the asset size and GitHub SHA-256 digest. Only newer stable releases with a compatible asset can be installed. The device replaces only the executable. If a release requires new libraries, scripts or other files, change the asset name in CI so older clients require a manual ZIP installation.

For manual recovery, close the app and restore `apps/fiio-disc-podcasts/fiio-disc-podcasts.bak` under the original executable name, or reinstall the ZIP while preserving `data`.

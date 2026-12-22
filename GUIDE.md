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
- `app/src/localization.c`, `localization.h` and `localization_strings.inc` contain the ten-language UI string table, system-locale detection, status translation and saved language preference.
- `app/src/text_keyboard.c` and `text_keyboard.h` define the per-language keyboard layouts, the saved enabled-layout set and the layout carousel.
- `app/compat/v273/` contains startup code for firmware 2.73.

## Check on the player

1. Install the package and launch Podcasts from the firmware file browser.
2. Connect to Wi-Fi, search by title and RSS URL, and subscribe to a feed.
3. Download an episode and confirm that it appears under `/Podcasts/` on the card.
4. Check playback, pause, seeking, and volume on the device.
5. Swipe down from the top edge to open Settings. Choose Language and check that labels update immediately and the choice persists after reopening the app. Open Keyboard layouts, toggle several layouts, and check that the keyboard layout button cycles only through the enabled layouts and persists after reopening the app.
6. Exit and reopen the app. Check that the library and playback position persist.

## Publish a release

Push a version tag matching `v*` to GitHub. The Build workflow packages the app and attaches `fiio-disc-podcasts.zip` to the release after a successful build.

### Wi-Fi updates on firmware 2.73

Install the first update-capable ZIP manually. Tap the vertical version on the right of the library, select a release and tap Install. Close and reopen Podcasts when installation finishes. Keep the card inserted and allow room for both the new executable and a backup.

Use stable tags such as `v1.0.3`. Release notes list non-merge commit subjects since the previous version tag, so write subjects that describe the changes to users. CI embeds the tag and uploads `podcasts-fw273-v1.bin` alongside the ZIP. The device reads public GitHub releases over HTTPS and checks the asset size and GitHub SHA-256 digest. Only newer stable releases with a compatible asset can be installed. The device replaces only the executable. If a release requires new libraries, scripts or other files, change the asset name in CI so older clients require a manual ZIP installation.

For manual recovery, close the app and restore `apps/fiio-disc-podcasts/fiio-disc-podcasts.bak` under the original executable name, or reinstall the ZIP while preserving `data`.

## Windows LVGL preview

From the repository root run `.\preview.ps1` in PowerShell. The local SDK must include the LVGL and FreeType sources. Use 64-bit Python 3.10+ with Tk, Pillow 10+ and MSYS2 UCRT64 GCC. Set `PREVIEW_CC` to an alternate GCC executable if needed. The preview prefers the local firmware font and falls back to Segoe UI. Override it with `PODCASTS_PREVIEW_FONT`.

- Click, drag, scroll with the wheel, swipe down from the top edge for Settings, or swipe from the left edge to go back. Keys 1–3 change zoom. F12 saves a transparent 360×360 PNG in `preview`. Escape closes the preview.
- Changes to UI sources, demo data or app headers restart the preview at the home screen. Use `.\preview.ps1 -NoWatch -Scale 1` to disable watching.
- Run `.\preview.ps1 -Screenshots` to regenerate the English app screenshots in `preview/` and localized screenshots for every supported language in `preview/localization/<locale>/`, plus a `preview/layouts/<locale>.webp` keyboard preview for every layout, as lossless WebP files without opening a window. Locales are `zh-CN`, `zh-TW`, `en`, `ja`, `ko`, `es`, `it`, `de`, `fr` and `ru`. The preview uses `PODCASTS_PREVIEW_LANGUAGE` to select a locale for a single run; the settings drawer, language, keyboard layout and keyboard screenshots are included. The device photo and stock player screenshots are preserved. The preview uses demo subscriptions, simulated downloads, battery and Wi-Fi. It does not install updates or access the player's storage.

## Navigation performance

The library, downloads, search results and episode lists each reuse up to ten rows. Scrolling loads more rows automatically. The device keeps up to 32 decoded thumbnails in RAM and stores 38×38 previews alongside cached artwork in `data/art-*.38bgra`. These files can be removed with the app closed. The original artwork and library are separate.

To measure a session, switch tabs, open a podcast and return from several episodes. Exit through the normal exit dialog. The app writes up to 64 recent transitions to `apps/fiio-disc-podcasts/data/navigation.csv` on the card. The file is replaced after the next session with transitions. The last column measures milliseconds from the latest input sample to the LVGL refresh callback for the changed screen or tab. It excludes later background artwork loads. Compare repeat visits separately from first visits.

Normal library saves use a background writer. Startup migration and shutdown wait for pending writes. If memory is too low for a snapshot or a thread cannot start, the app falls back to a synchronous save.

# fiio-disc-podcasts

[photo.jpg](preview/photo.jpg)

![Application on the FiiO Snowsky Disc](preview/photo.jpg)

**English** · [Русский](README.ru.md)

A podcast app for the FiiO Snowsky Disc. Search for podcasts by name or RSS URL, subscribe, and download episodes over Wi-Fi. Play downloaded episodes in the stock player from the `Podcasts` folder at the root of the card.

## Languages

The app is available in Simplified Chinese, Traditional Chinese, English, Japanese, Korean, Spanish, Italian, German, French and Russian. On first launch it follows the player's system language and falls back to English. Swipe down from the top edge to open the settings drawer, then tap **Language** to choose another language; the selection is saved for later launches. The same drawer lets you enable **Keyboard layouts** for any supported language. The keyboard layout button cycles through the enabled layouts only and defaults to the interface language plus English.

Localized preview screenshots are in [preview/localization](preview/localization), and keyboard layout previews for every language are in [preview/layouts](preview/layouts).

## Install on firmware 2.73

1. Download `fiio-disc-podcasts.zip` from the [latest release](https://github.com/Relorer/fiio-disc-podcasts/releases/latest) and extract it.
2. Connect the microSD card to your computer. Create an `apps` folder at the root if needed. If you already have `apps/fiio-disc-podcasts`, move it to a backup outside `apps`.
3. Copy the extracted `fiio-disc-podcasts` folder into `apps`. Check that the card contains `apps/fiio-disc-podcasts/app.json`. To keep subscriptions and settings, copy the old `data` folder into the new installation.
4. Insert the card. In the stock file browser, open `apps/fiio-disc-podcasts/app.json` to register and launch **Podcasts**.
5. For search and downloads, connect to Wi-Fi in the stock firmware settings.

## Screenshots

| ![Podcasts](preview/podcasts.webp) | ![Episodes](preview/episodes.webp) |
| --- | --- |
| ![Search](preview/search.webp) | ![Search results](preview/search-results.webp) |
| ![Episode](preview/episode.webp) | ![Downloads](preview/downloads.webp) |
| ![Find episodes](preview/filter.webp) | ![Updates](preview/updates.webp) |
| ![Now playing](preview/now-playing.webp) | ![Track info](preview/track-info.webp) |

[Build and release instructions](GUIDE.md)

Feed refresh and the download queue draw on ideas from [AntennaPod](https://github.com/AntennaPod/AntennaPod).

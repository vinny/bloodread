# BloodRead

[![Blood Tests](https://github.com/vinny/bloodread/actions/workflows/blood-tests.yml/badge.svg)](https://github.com/vinny/bloodread/actions/workflows/blood-tests.yml)
[![Release APK](https://github.com/vinny/bloodread/actions/workflows/release-apk.yml/badge.svg)](https://github.com/vinny/bloodread/actions/workflows/release-apk.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![Listed on blood.so](.github/badges/blood-so.svg)](https://blood.so/project/vinny--bloodread/?utm_source=github&utm_medium=badge)
[![BloodPkg](https://bloodpkg.org/badge/vinny/bloodread.svg)](https://bloodpkg.org/pkg/vinny/bloodread/)
[![Ko-fi](https://img.shields.io/badge/Ko--fi-Support-FF5E5B?logo=ko-fi&logoColor=white)](https://ko-fi.com/vinny1)

Lightweight Android reader for manga, comics (`CBZ/ZIP` + `ComicInfo.xml`), PDFs, and EPUBs built with [Blood](https://github.com/anomalyco/blood), [blood-android-fs](https://github.com/vinny/blood-android-fs), and [blood-iconify](https://github.com/vinny/blood-iconify).

## Download

Grab the latest signed `arm64-v8a` APK from the [Releases page](https://github.com/vinny/bloodread/releases/latest).

1. Download `bloodread.apk` from the latest release.
2. Open it on your Android device (API 28+, `arm64-v8a`) and allow installing from unknown sources if prompted.

## What it aims to do

- Read straight from user-granted folders via Android's Storage Access Framework (`ACTION_OPEN_DOCUMENT_TREE`) without scanning the whole device.
- Keep your real folder hierarchy intact instead of flattening or duplicating files.
- Open archives without extracting entire books to disk.
- Keep the interface quiet so covers and pages stay in focus: Light (warm paper), Dark (graphite), and OLED (true black) themes with a muted crimson accent.

## Supported formats

| Format | Status | Engine |
| :--- | :--- | :--- |
| `CBZ` / `ZIP` + `ComicInfo.xml` | Supported | `pkg/zip`, `pkg/xml`, `pkg/image` + Android `ZipFile`/`BitmapFactory` |
| `PDF` | Supported | `pkg/pdf` (metadata/text) + Android `PdfRenderer` |
| `EPUB` | Supported | `pkg/epub` (metadata, spine, covers, XHTML text) + `StaticLayout` pagination (`ZipFile` fallback `> 32 MiB`) |

## Layout

- `src/theme/tokens.blood` — color palettes (`Light`, `Dark`, `OLED`), typography, spacing, and radii tokens
- `src/app/` — app state, routes, reading settings, and message update logic
- `src/library/` — book models, `blood-android-fs` adapter, and JSON store
- `src/reader/` — unified reader interface, `CBZ/ZIP`, `ComicInfo.xml`, and `PDF` metadata helpers
- `src/screens/` — `Library`, `Folders`, `Reader`, and `Quick Settings` views
- `tests/` — host-side unit and `AndroidFs.Mock` integration tests

## Requirements

- **Blood `v0.0.30`** (pre-alpha; no backwards compatibility guarantee before `1.0`)
- **[blood-android-fs](https://github.com/vinny/blood-android-fs) `v0.2.4`** (vendored under `deps/blood-android-fs`)
- **[blood-iconify](https://github.com/vinny/blood-iconify) `v0.2.4`** + `blood_iconify_ui` (vendored under `deps/blood-iconify`, rasterizes the 12 UI icons on-device in pure Blood via `pkg/svg`)
- **For Android builds:** Android NDK (`arm64-v8a`) and SDK build-tools

## Checks and tests

```sh
blood check
blood test tests/
```

## Android build (no Gradle)

```powershell
pwsh -File scripts/build-apk.ps1
```

Outputs a signed `arm64-v8a` APK at `dist/bloodread.apk` and cleans `build/` automatically.

### Measured on moto g85 5G (Android 16, API 36)

| Metric | Value |
| :--- | ---: |
| Signed debug APK (`dist/bloodread.apk`) | 463,732 B |
| Stripped `libbloodread.so` | 354,424 B |
| Cold start (`am start -W`) | ~190–350 ms |
| Core host tests (`blood test tests/`) | 15/15 passing |

## AI disclosure

This project was developed with AI assistance. Review and test the code against your target Blood version and Android devices before using it in production.

## License

MIT — see [LICENSE](LICENSE).

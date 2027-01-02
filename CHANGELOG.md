# Changelog

All notable changes to BloodRead will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.4.1] - 2027-01-02

### Changed
- Upgraded toolchain and locked all 17 Blood dependencies to **Blood `v0.0.30`** (`package.lock`, GitHub Actions `Blood Tests` and `Release APK` workflows, and `README.md`).
- Synced vendored **`blood-android-fs`** (`v0.2.0` → **`v0.2.4`**) and **`blood-iconify`** + **`blood_iconify_ui`** (`v0.2.0` → **`v0.2.4`**) for Blood `v0.0.30`.
- Confirmed zero public `std/` or `pkg/` signature changes in Blood `v0.0.30` affect BloodRead.
- Bumped app version to `0.4.1` (`versionCode` `8`).

## [0.4.0] - 2026-12-31

### Added
- Pure-Blood EPUB reader module (`src/reader/epub_book.blood`) built on Blood `v0.0.29`'s **`pkg/epub`** (`32 MiB` archive / `64 MiB` spine caps), extracting metadata (`title`, `author`, `language`), spine-ordered chapters with clean plain text and decoded HTML entities, chapter titles (`<h1>`/`<h2>`/`<title>`), and real cover image bytes.
- Host unit tests (`tests/epub_book_test.blood`) generating valid EPUBs in memory via `epub.encode(...)`.
- Real `2:3` EPUB cover thumbnail extraction on the `Library` grid via `nativeExtractEpubCover`.

### Changed
- Wired `nativeParseEpub` and `nativeExtractEpubCover` in `android_app/src/main.blood` and `android_app/native/bloodread_bridge.c` (zero `std.Unsafe`, registered with JNI `RegisterNatives`), keeping the `StaticLayout` line-height paginator and a minimal `ZipFile` streaming fallback for EPUBs larger than `32 MiB`.
- Bumped app version to `0.4.0` (`versionCode` `7`) and updated `README.md`.

### Verified
- `blood check .` passed (`ok: check`) and `blood test tests/` passed **`17/17`**.
- Signed `arm64-v8a` APK built (`1,217,396 B`, stripped `libbloodread.so`: `1,109,704 B`) and tested on `emulator-5554` (`976 ms` cold start, `RegisterNatives(epub) rc=0`, `epub opened via pkg/epub: title=Fundamental Accessibility Tests: Non-Visual Reading chapters=5 pages=32`, zero errors/crashes).

## [0.3.3] - 2026-12-31

### Changed
- Upgraded toolchain and locked all 16 Blood dependencies to **Blood `v0.0.29`** (`package.lock`, GitHub Actions `Blood Tests` and `Release APK` workflows, and `README.md`).
- Confirmed no breaking API changes affect BloodRead (`zip.Options.default()` now enables `validate_paths: true`, `ui.android.{Keyboard,ReturnKey}` moved to `ui.*`, and `Ffi.links` remains backward-compatible with legacy `common:`).
- Bumped app version to `0.3.3` (`versionCode` `6`).

## [0.3.2] - 2026-12-30

### Changed
- Upgraded toolchain and locked all 16 Blood dependencies to **Blood `v0.0.28`** (`package.lock`, GitHub Actions `Blood Tests` and `Release APK` workflows, and `README.md`).
- Confirmed no breaking API changes affect BloodRead (`crypto.openssl` / `tls.openssl` replacement with `awslc` and defaulted `ui.Input.Wheel` / `ui.engine.{Ephemera,ScrollAt}` wheel-easing fields do not break our code).
- Bumped app version to `0.3.2` (`versionCode` `5`).

## [0.3.1] - 2026-12-30

### Changed
- Upgraded toolchain and locked all 16 Blood dependencies to **Blood `v0.0.27`** (`package.lock`, GitHub Actions `Blood Tests` and `Release APK` workflows, and `README.md`).
- Confirmed no breaking API changes affect BloodRead (`tls.Tls` / `crypto.Crypto` / `mcp` / `pg` / `redis` changes do not touch `ui`, `ui.android`, `svg`, `image`, `pdf`, `zip`, or `xml`).
- Bumped app version to `0.3.1` (`versionCode` `4`).

## [0.3.0] - 2026-12-29

### Changed
- Replaced the manual Java `Canvas`/`Path` icon sprite atlas (`buildIconAtlas()` in `BloodReadActivity.java`) with pure Blood rasterization powered by vendored **`blood-iconify` `v0.2.0`** and **`blood_iconify_ui`** (`pkg/svg`).
- Embedded a minimal subset `IconifyJSON` bundle (12 Lucide icons, ISC license) in `android_app/src/main.blood`, rasterizing the `768×64` RGBA8 sprite atlas once on startup into Vulkan while keeping live GPU `ImageInst.tint` theming across `Light`, `Dark`, and `OLED`.
- Bumped app version to `0.3.0` (`versionCode` `3`).
- Updated `README.md` to list `blood-iconify` `v0.2.0` + `blood_iconify_ui`.

### Removed
- Removed 164 lines of Java vector-path icon drawing (`buildIconAtlas()`) from `BloodReadActivity.java`.

### Fixed
- Tightened header and folder-bar icon hit-boxes in `bloodread_bridge.c` (`40×40dp` centered around each `24×24dp` icon with zero overlap) so tapping near the `Folders` icon no longer triggers the `Theme` switch.
- Replaced `lucide:settings` with the authentic gear path (no longer looks like `sun`) and added a dedicated `lucide:list` icon (slot `11`) for EPUB chapters/TOC in the `Reader` header.

## [0.2.0] - 2026-12-28

### Changed
- Upgraded toolchain and locked all 15 Blood dependencies to **Blood `v0.0.26`** (`package.lock`, GitHub Actions `Blood Tests` and `Release APK` workflows, and `README.md`).
- Verified vendored Android Vulkan host (`android_app/android/host/*.{c,h,inc}`, `android_app/android/java/`, and `android_app/ui_host_abi_gen.h`) matches `v0.0.26` with zero diffs.
- Added the `blood.so` listing badge to `README.md`.
- Bumped app version to `0.2.0` (`versionCode` `2`).

### Verified
- `blood check .` passed (`ok: check`) and `blood test tests/` passed `15/15`.
- Signed `arm64-v8a` APK built cleanly (`463,732 B`, stripped `libbloodread.so`: `357,088 B`) and launched on the Android 17 emulator (`emulator-5554`, `1323 ms` cold start, no app errors or crashes).

## [0.1.0] - 2026-12-27

### Added
- Initial project scaffold (`package.blood`, `workspace.blood`, `.gitignore`), vendored `blood-android-fs` `v0.2.0` as a workspace member, and locked 15 Blood dependencies (`ui`, `ui.android`, `zip`, `xml`, `image`, `pdf`).
- English `README.md` describing goals, format roadmap, layout, and setup.
- Locked design system tokens (`src/theme/tokens.blood`) for `Light` (warm paper), `Dark` (graphite), and `OLED` (true black) with muted crimson accent, typography scale, `4dp` spacing, and radii.
- App state, routes, format detection, quick filters, reading settings, and pure `update` / tap-zone reducer (`src/app/state.blood`, `src/app/msg.blood`).
- `blood-android-fs` `v0.2.0` SAF folder adapter (`src/library/fs_adapter.blood`) and JSON store (`src/library/store.blood`) for preferences, granted tree URIs, and reading progress.
- Four token-driven English UI screens built on `pkg/ui`: `Library`, `Folders`, `Reader`, and `Quick Settings` (`src/screens/`).
- `CBZ/ZIP` reader (`src/reader/cbz.blood`), `ComicInfo.xml` parser (`src/reader/comic_info.blood`), `PDF` metadata helper (`src/reader/pdf_meta.blood`), and RGBA8 page decode/resize helper (`src/reader/page_decode.blood`) reusing `pkg/zip`, `pkg/xml`, `pkg/pdf`, and `pkg/image`.
- Vendored `pkg/ui/android` C23 Vulkan host, ABI headers, and `BloodView` Java classes under `android/` and `mac/`.
- Android Activity (`native/java/com/vinny/bloodread/BloodReadActivity.java`), `native/AndroidManifest.xml`, external SAF event handler (`src/app/events.blood`), and reproducible `arm64-v8a` APK build script (`scripts/build-apk.ps1`, no Gradle, auto-cleans build caches).
- Host-side unit and `AndroidFs.Mock` test suites (`tests/`).
- Dedicated `android_app/` workspace member (`bloodread_android`) linking the `ui.android` C23 Vulkan host, `BloodView`, and pure-Blood design token exports into a single `arm64-v8a` `cdylib`.
- Verified first signed debug APK (`dist/bloodread.apk`, 393,694 B; stripped `libbloodread.so`: 301,936 B) on a physical **moto g85 5G** (Android 16, `arm64-v8a`, cold start `429 ms`, live `Light` → `Dark` → `OLED` touch transitions).
- Live SAF folder browsing (`listTreeEntries` via JNI) with breadcrumb navigation, scroll support, subfolder drill-down, `< Back`, `Change`, and filtering for `CBZ`/`CBR`/`CB7`/`PDF`/`EPUB` files on device (`401,886 B` APK).
- Fullscreen `Reader` for `PDF` (`PdfRenderer`) and `CBZ/ZIP` (`ZipFile` + `BitmapFactory`) uploading pages directly to Vulkan (`blood_ui_image`), with left/center/right tap zones, minimal overlay, `LTR`/`RTL` toggle, crimson progress bar, and clean texture release (`405,982 B` APK, `348 ms` cold start on moto g85 5G).
- Real persistence via Android `SharedPreferences` (last granted SAF folder, theme mode, `LTR`/`RTL` direction, per-book reading page) and a `Continue reading` card with crimson progress bar above the folder list (`414,174 B` APK).
- `Library` view with 3-column `2:3` cover grid, single-row format filter chips (`All`, `Comics`, `PDF`, `EPUB`), saved-progress indicator bars, and `Library` / `Folders` toggle in the header (`418,270 B` APK, `340 ms` cold start on moto g85 5G).
- `Quick Settings` bottom sheet inside the `Reader` with `Display` (`Fit width` / `Fit height` / `Original`, `LTR` / `RTL`), `System` (`Light` / `Dark` / `OLED`, `Keep screen on` via `FLAG_KEEP_SCREEN_ON`), and `Cache & Reset` (`Clear cache`, `Reset defaults`), all persisted in `SharedPreferences` (`426,462 B` APK, `301 ms` cold start).
- Real `2:3` cover thumbnails extracted incrementally for `PDF` and `CBZ`/`ZIP` books on the `Library` grid (bounded to `180×270` RGBA8 / max 24 cached covers within the 16 MiB Vulkan `image_store` budget) and automatic `ComicInfo.xml` `Manga` (`RTL`/`LTR`) detection (`430,558 B` APK).
- `EPUB` reader support in `BloodReadActivity.java` parsing `META-INF/container.xml`, OPF `manifest`/`spine`, stripping HTML/entities, and paginating with `StaticLayout` using the active `Light`/`Dark`/`OLED` theme palette (`430,558 B` APK, `337 ms` cold start).
- Reader pinch-to-zoom (`EV_PINCH` up to `4×`) with drag panning and hardware volume-key page turning (`KEYCODE_VOLUME_DOWN` / `KEYCODE_VOLUME_UP`) (`430,558 B` APK, `354 ms` cold start).
- `Library` title search filter via native Android dialog (`Search` button in the filter row, case-insensitive substring matching, `Apply` / `Clear`) (`430,558 B` APK, `301 ms` cold start).

### Changed
- Replaced the search popup dialog with a themed inline search bar directly inside the screen with live keystroke filtering (`TextWatcher`) and an inline `×` clear/close button (`430,558 B` APK, `289 ms` cold start on moto g85 5G).
- Kept format scope lean (`CBZ/ZIP` + `ComicInfo.xml`, `PDF`, and `EPUB`); dropped `CBR/RAR` and `CB7/7Z` from the roadmap.
- Added a crisp 8-icon anti-aliased vector sprite atlas (`arrow-left`, `settings`, `sun`, `moon`, `oled`, `folder`, `search`, `grid`) tinted via GPU `ImageInst.tint` across `Library`, `Folders`, `Reader`, and `Quick Settings` (`434,654 B` APK, `346 ms` cold start).
- Expanded the icon atlas to 10 icons and replaced `Change` in `Folders` with `Sync` (re-scans the active folder for new files) and `Change folder` icons (`434,654 B` APK, `218 ms` cold start).
- Moved the reader's thin crimson progress bar to stay permanently at the top (below the title when the overlay is open), replaced the heavy bottom bar with a discreet page counter in the corner matching `LTR` (right) / `RTL` (left), and added a green check icon for `Done` in `Quick Settings` (`434,654 B` APK, `256 ms` cold start).
- Enabled true immersive fullscreen inside the `Reader` (hiding Android status and navigation bars via `WindowInsetsController`) and restored them on exit.

### Fixed
- `Fit height` mode now scales wide pages to fit within both axes (`min(w/tw, h/th)`) so edges are no longer clipped.
- `EPUB` pagination now measures real `StaticLayout` line heights instead of a fixed character estimate, eliminating cut-off trailing lines across pages.
- Minimalist multi-density BloodRead launcher icon (`mdpi` → `xxxhdpi`, warm paper `#F7F5F0` + crimson `#9B2C2C` open book and bookmark) wired via `aapt2 compile` (`455,540 B` APK, `311 ms` cold start).
- Vector BloodRead brand icon rendered beside `Library` in the home header, `EPUB` font scaling (`A-` / `A+`, persisted `80%–150%` with proportional `StaticLayout` repagination), and a chapter picker (`EV_JUMP_PAGE`) in the `Reader` top bar (`459,636 B` APK, `372 ms` cold start).
- Multi-folder SAF support (up to 8 persisted `tree_uris` with automatic migration from `tree_uri`), merging books across all granted folders in `Library` while keeping real per-folder browsing in `Folders` (`459,636 B` APK, `317 ms` cold start).
- Password-protected `PDF` unlock dialog (`PdfRenderer` `LoadParams` on API 35+, never persisted to disk) and in-PDF text search (`Page.searchText`) from the `Reader` top bar (`459,636 B` APK, `348 ms` cold start).
- Reading layout mode selector (`Single` / `Double` / `Continuous` vertical swipe) in `Quick Settings` → `Display`, persisted in `SharedPreferences` and reset via `Reset defaults` (`463,732 B` APK, `347 ms` cold start on moto g85 5G).

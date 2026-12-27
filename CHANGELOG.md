# Changelog

All notable changes to BloodRead will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- Initial project scaffold (`package.blood`, `workspace.blood`, `.gitignore`), vendored `blood-android-fs` `v0.2.0` as a workspace member, and locked 15 Blood dependencies (`ui`, `ui.android`, `zip`, `xml`, `image`, `pdf`).
- English `README.md` describing goals, format roadmap, layout, and setup.
- Locked design system tokens (`src/theme/tokens.blood`) for `Light` (warm paper), `Dark` (graphite), and `OLED` (true black) with muted crimson accent, typography scale, `4dp` spacing, and radii.
- App state, routes, format detection, quick filters, reading settings, and pure `update` / tap-zone reducer (`src/app/state.blood`, `src/app/msg.blood`).
- `blood-android-fs` `v0.2.0` SAF folder adapter (`src/library/fs_adapter.blood`) and JSON store (`src/library/store.blood`) for preferences, granted tree URIs, and reading progress.
- Four token-driven English UI screens built on `pkg/ui`: `Library`, `Folders`, `Reader`, and `Quick Settings` (`src/screens/`).
- `CBZ/ZIP` reader (`src/reader/cbz.blood`), `ComicInfo.xml` parser (`src/reader/comic_info.blood`), and `PDF` metadata helper (`src/reader/pdf_meta.blood`) reusing `pkg/zip`, `pkg/xml`, and `pkg/pdf`.
- Host-side unit and `AndroidFs.Mock` test suites (`tests/`).

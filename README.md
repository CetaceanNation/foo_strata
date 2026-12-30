# Strata (`foo_strata`)

A native x64 layered library and playlist browser component for **foobar2000 v2+**, inspired by the x86-only EsPlaylist (`foo_uie_esplaylist`).

It registers as a **Columns UI** panel (**Playlist views → Strata**). A Default UI element registration is also present as a scaffold while development focuses on the Columns UI panel.

## Features

- **Multi-layer grouping presets** — Configure custom grouping presets with any number of layers (e.g. Artist → Album), reorder layers, and edit each layer's grouping expression, title, side info, artwork type (`None`, `Front`, `Back`, `Artist`, `Disc`), and optional representative-track sort expression.
- **Layer display modes** — Choose per layer between:
  - *Focused group only*
  - *All groups with headers*
  - *Drawer (expand inline)*
- **Library and active-playlist browsing** — Switch between **Browse Library** and **Browse Active Playlist** from the panel context menu.
- **Asynchronous search** — Debounced search (250 ms) that filters on a background thread across formatted group metadata.
- **Lazy artwork loading & caching** — Parallel worker pool with configurable thread count, in-memory LRU cache, size-bucketed disk thumbnail cache with configurable max size, and on-demand reload/clear cache controls.
- **Representative cover overrides** — Pin a child group's track as the parent group's cover from the context menu, or reset it back to automatic selection.
- **Styled TitleFormat rendering** — Renders `$rgb()` color marks with word wrapping, CJK-aware break points, and ellipsis truncation in group titles and side info.
- **Configurable click & playlist actions** — Separate single-click, double-click, and middle-click actions for Library and Playlist modes (None, Select group, Open group, Replace active playlist, Add to active playlist, Add to playback queue), plus optional middle-click group toggle.
- **Native integration** — Drag-and-drop, foobar2000 native context menus, Send to / Add to Playlist submenus, tile scaling/zoom, and persistent navigation/scroll/search state.
- **Preferences UI** — Configure Grouping presets, Behaviour, and Advanced cache/thread settings under **Preferences → Tools → Strata**.

## Custom Title Formatting

Strata provides the following custom fields and functions for group title and side-info expressions:

### Fields

- `%es_subgroup_count%` — Number of tracks in the displayed group.
- `%es_subgroup_length%` — Summed duration of the tracks in the group (`h:mm:ss`).
- `%es_group_count%` — Number of distinct child groups under the displayed group (evaluated using the next layer's grouping expression, e.g. album count under an artist).

### Functions

- `$es_count_text(field)` — Lists unique non-empty values of a metadata field across the group (prefixed with `1x` when multiple distinct values exist, e.g. `1x Vinyl, 1x CD`).
- `$es_count_text(textExpression, keyExpression)` — Compound-key form. Evaluates both expressions for each track, deduplicates `(text, key)` pairs, and counts remaining entries by `text`. For example, `$es_count_text(%media%,%discnumber%)` can produce `2x Vinyl, 1x CD` regardless of track count per disc.
- `$es_catno_range(value)` — Deduplicates semicolon/comma-separated catalog numbers (ignoring `[none]`) and collapses consecutive numbered entries sharing a prefix and digit width into compact ranges (e.g. `CAT-01, CAT-02, CAT-03` → `CAT-01~3`).

## Requirements for Building

- **Windows** (x64 target)
- **Visual Studio 2022** (or Build Tools) with:
  - *Desktop development with C++* workload (MSVC toolset `v143`, C++20)
  - Windows 10 SDK
  - C++ ATL for latest v143 build tools
- **PowerShell 5.1+** (included with Windows)
- Optional: **Git** (used to clone `columns_ui-sdk`; falls back to a zip download if unavailable) and **7-Zip** (only needed if the foobar2000 SDK archive uses `.7z`).

### External SDKs (not committed to this repo)

To keep this repository focused on Strata's own source code, external SDKs live under `third-party/` and are excluded via `.gitignore`:

- [foobar2000 SDK](https://www.foobar2000.org/SDK) — placed in `third-party/SDK-YYYY-MM-DD/`
- [Columns UI SDK](https://github.com/reupen/columns_ui-sdk) — placed in `third-party/columns_ui-sdk/`
- [WTL (Windows Template Library)](https://sourceforge.net/projects/wtl/) — placed in `third-party/WTL*/` (using its `Include/` directory)

## Building

Run from PowerShell at the repository root:

```powershell
.\build.ps1
```

On a fresh machine, `build.ps1` will:

1. Locate Visual Studio (`VsDevCmd.bat`) using `vswhere.exe`.
2. Check for existing `SDK-*`, `columns_ui-sdk`, and `WTL*` folders in `third-party/`.
3. Automatically download and extract any missing SDKs into `third-party/`.
4. Build `src\foo_strata.vcxproj` for `x64` (`Release` by default).
5. Package `foo_strata.fb2k-component` (a zip archive containing `x64/foo_strata.dll`).

Build outputs are written to:

```text
src\bin\x64\Release\foo_strata.dll
src\bin\x64\Release\foo_strata.fb2k-component
```

### Build Script Options

```powershell
# Debug build
.\build.ps1 -Configuration Debug

# Fail instead of downloading missing SDKs (offline builds)
.\build.ps1 -SkipSdkDownload

# Skip creating foo_strata.fb2k-component
.\build.ps1 -SkipPackage

# Override SDK locations explicitly
.\build.ps1 -Fb2kSdkDir "C:\path\to\SDK-2026-12-03" -ColumnsUiSdkDir "C:\path\to\columns_ui-sdk" -WtlIncludeDir "C:\path\to\WTL\Include"
```

You can also open or build `src\foo_strata.vcxproj` directly with MSBuild using the same properties (`Fb2kSdkDir`, `ColumnsUiSdkDir`, `WtlIncludeDir`).

## Installation

1. Open foobar2000 and go to **Preferences → Components → Install…** (or drag and drop `foo_strata.fb2k-component` into the Components list).
2. Apply and restart foobar2000.
3. In Columns UI layout editing, add **Playlist views → Strata**.
4. Configure grouping presets, behaviour, and caching under **Preferences → Tools → Strata**.

## Disclaimer

This plugin was built in combination through ChatGPT Codex and Antigravity.

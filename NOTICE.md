# Notice

## Who holds the copyright

OES Enterprise is owned by **Maksym Korniienko**, who wrote most of the platform and publishes
it as **Open Enterprise Solutions** (<https://github.com/open-enterprise-solutions>). He holds
the copyright and grants the licenses: the noncommercial one in [LICENSE.md](LICENSE.md) and
the commercial ones.

The copyright is registered in Ukraine: certificate No. 153498 of 9 December 2026, issued by the
Ukrainian National Office for Intellectual Property and Innovations for the computer program
"OES Enterprise (Open Enterprise Solutions)". It names Maksym Korniienko as the author.

File headers name him **Maxim Kornienko** (an earlier transliteration of the same name), and
most of his commits are signed **nouverbe**; both are him.

Open Enterprise Solutions is not yet registered as a company. Once it is, he may assign the
rights to it, and the grants received under [CONTRIBUTING.md](CONTRIBUTING.md) go with them.
Everyone else's work is contributed under that grant, in return for the platform free for
noncommercial use and for evaluation.

## Contributors

People who improved this platform and let it be licensed as it is. A contribution accepted
here goes into something owned and sold by Maksym Korniienko as Open Enterprise Solutions and
is not paid for — see [CONTRIBUTING.md](CONTRIBUTING.md), which says so plainly.

Their credit is the history itself. A pull request is merged as it is, not squashed, so every
contributor stays the author of their own commits, and the repository's contributor list on
GitHub names them. It is not copied here by hand, because a copy kept by hand drifts from the
record it copies.

## Third-party components

These keep their own licenses. Nothing in LICENSE.md changes or overrides them.

| Component | Where | License |
|---|---|---|
| wxWidgets | `src/3rdparty/wxWidgets` (git submodule) | wxWindows Library Licence |
| cpp-httplib | `src/3rdparty/cpp-httplib` (submodule) | MIT |
| Mbed TLS | `src/3rdparty/mbedtls` (submodule) | Apache-2.0 |
| nlohmann/json | `src/3rdparty/nlohmann` (submodule) | MIT |
| Asio (standalone) | `src/3rdparty/asio` (submodule) | Boost Software License 1.0 |
| llhttp | `src/3rdparty/llhttp` (submodule) | MIT |
| LodePNG | `src/3rdparty/lodepng` (submodule) | zlib |
| lunasvg | `src/3rdparty/lunasvg` (submodule) | MIT |
| plutovg | `src/3rdparty/lunasvg/plutovg` (inside lunasvg) | MIT; its rasterizer and stroker derive from FreeType (FreeType License, `plutovg/source/FTL.TXT` — credit below), its font and image readers are stb's (public domain / MIT) |
| libharu 2.4.6 | `src/3rdparty/libharu` (submodule) | zlib/libpng (`src/3rdparty/libharu/LICENSE`) |
| zint 2.16.0 | `src/3rdparty/zint` (submodule; its encoding library `backend/` alone is built) | BSD-3-Clause (`src/3rdparty/zint/LICENSE`) |
| Expat | `src/3rdparty/expat` (submodule) | MIT |
| Scintilla 5.6.9 | `src/3rdparty/scintilla` (a release copy) | Scintilla's (`src/3rdparty/scintilla/License.txt`) |
| Lexilla 5.5.5 | `src/3rdparty/lexilla` (submodule) | Scintilla's (`src/3rdparty/lexilla/License.txt`) |
| ICU 79.1 | `src/3rdparty/icu` (submodule; its data built into the core) | Unicode License V3 (`src/3rdparty/icu/LICENSE`, with the notices of the data it carries) |
| SQLite | `src/engine/backend/databaseLayer/sqllite/engine` | public domain |
| Firebird client headers | `src/engine/backend/databaseLayer/firebird/engine` | InterBase Public License 1.0 / IDPL, per file header |
| Liberation fonts 2.1.5 | `fonts/` (the release's TTF files, as released; embedded into a PDF the engine writes) | SIL Open Font License 1.1 (`fonts/LICENSE`) |

The FreeType License asks for this credit in the documentation of a program that uses its code (plutovg's):
Portions of this software are copyright © 2014 The FreeType Project (www.freetype.org). All rights reserved.

## wxWidgets-derived sources inside the engine

Some of the widget layer is a **fork** of wxWidgets code rather than a use of it: the
data-view control, the grid, the tree control, the property grid, the docking windows (wxAUI), the
styled text control, the document/view layer and the wxUniversal
controls (deskgui/univ) were taken from wxWidgets, and the tree-list control from wxCode's
wxTreeListCtrl, and changed in place. Those files carry the original notices and remain under
the **wxWindows Library Licence**, whatever the rest of this repository is licensed under. So
do two property-grid cells — the font cell (wxPropertyGrid's wxFontProperty) and the size cell
(the wxPropertyGrid sample's wxSizeProperty) — which name their source in a comment.
A derivative of a library cannot be relicensed by the party deriving it, and this notice
is here so that no one has to reconstruct that from file headers.

They live in:

| Directory | Files |
|---|---|
| `src/engine/deskgui/univ/grid` | 9 |
| `src/engine/deskgui/univ/dataview` | 8 |
| `src/engine/deskgui/univ/propgrid` | 17 |
| `src/engine/deskgui/univ/aui` | 12 |
| `src/engine/deskgui/univ/stc` (wxStyledTextCtrl, over Scintilla) | 10 |
| `src/engine/deskgui/univ/ctrl` (wxUniversal's; treelistctrl's 2 among them) | 22 |
| `src/engine/deskgui/univ` (its root: wxUniversal's) | 27 |
| `src/engine/deskgui/docview`, `src/engine/frmserver/docView` | 2 + 2 |
| `src/engine/frmclient/propertyManager/property/advprop` (advpropFont, advpropSize) | 2 |
| `src/engine/core/localization` (dictionary.cpp: the plural-forms calculator) | 1 |
| `src/engine/core` (fdatetimeParse.cpp: the free-form date and time reader) | 1 |
| `lang/<code>` (open_es.po: the entries of the strings the forked code keeps from wxWidgets are its translations, from its `locale/<code>.po`) | 2 |

The per-file notices are authoritative; the table is a map, not a substitute. See
`docs/private/wx-fork.md` (private) for what was changed and why.

## Icons

Two icons in the studio come from **[icons8](https://icons8.com)** and are used under its
free tier, which requires attribution:

| Icon | Where it is used | Source |
|---|---|---|
| *switch host* | the start page — tab, menu item, workspace editor | icons8 |
| *ai* | the assistant — tab and menu item | icons8 |

Both are downscaled to 16px and embedded as base64 in
`src/engine/core/picturePredefined.cpp`, where each carries a comment pointing here.

⚠ This section was missing until 2026-08-31 even though the code had said for months that the
credit "is kept in the docs" — the note existed, the attribution did not. It is here rather
than in the private `docs/private` submodule for the reason that matters: an obligation to a third
party has to survive somebody not having access to the documentation.

## Documentation

The design documentation moved to a private repository on 2026-08-23 and is attached here
as the `docs/private` submodule. It resolves for members of the Open Enterprise Solutions
organisation and is simply absent for everyone else — the build does not need it, and CI
fetches every submodule but this one. What a contributor needs — how we
work, the build, portability, the architecture — is public, in `docs/`.

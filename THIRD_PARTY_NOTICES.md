# Third-party notices

KDE neon builds may include a static copy of fmt 12.1.0 (MIT) when the system
fmt is older than the pinned DwarFS engine requires. These packages include
the fmt license and source archive alongside the DwarFS source material.

The private C++ engine embeds checksum-pinned DwarFS 0.15.10. Its exact release
source archive and the local extractor patches are shipped in
`/usr/share/dwarfsctl/sources/`; copyright and
license texts are in `/usr/share/licenses/dwarfsctl/`. See
`CONTRIBUTING.md` for the source and redistribution boundary. The download URL
and integrity pin are recorded in `packaging/build-reader.sh`. The patches add
an opt-in extractor option to preserve selected empty directories and reject
unsafe stored filename components before extraction writes begin.

DwarFS common, reader, decompressor and extractor libraries are MIT-licensed.
Writer/rewrite and relevant tool code are GPL-3.0-or-later. The combined
application is GPL-3.0-or-later. Bundled upstream components include ricepp, FSST
and frozen/Thrift; retain their per-file notices and licenses in the source
archive. Release bundles include corresponding application source and scripts.

Header dependencies include Boost, nlohmann JSON, range-v3, parallel-hashmap,
utf8cpp and toml++. Their distribution notices are collected in the package.
Qt 6 and KDE Frameworks 6 are shared distribution dependencies with their
respective LGPL/GPL/MIT terms. Compression libraries, OpenSSL, libarchive,
libfuse and coreutils are also supplied by the distribution, with its copyright
and source packages. The app does not ship external DwarFS executables.

Standalone Flatpak and AppImage editions bundle their Qt, KDE and supporting
shared libraries. Their distribution copyright notices and exact Debian
package/source versions are included in the app. Matching Debian source
packages, patches and the AppImage type 2 runtime source are published as
`dwarfsctl-VERSION-portable-dependencies.tar.xz` beside the downloads. The
runtime includes MIT-licensed code and static dependencies with their own
terms, including LGPL-licensed libfuse. Its sources, patch and build recipe
are included so the runtime can be rebuilt and relinked.

The two local extractor patches retain the MIT terms of the upstream files
they modify. The DwarFS Utility AppStream metadata is dedicated under CC0-1.0.

Richard Majewski created the main About illustration using GPT‑5.5 Pro and
ChatGPT Images 2.0. The four About shortcut icons (homepage, GitHub repository,
OpenDesktop listing, and GPLv3+ license) were created with image generation in
OpenAI Codex. The PNG files are kept in `kde/tray/resources/about/`. The app,
volume, tray, and MIME icons are maintained as SVG in the source tree.

DwarFS is a separate project by Marcus Holland-Moritz and contributors. This
unofficial KDE integration is not affiliated with or endorsed by DwarFS.

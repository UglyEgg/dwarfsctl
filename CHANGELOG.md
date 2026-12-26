# Changelog

This file records release changes.

## 1.5.0

- Compare two images in Utility or select two images in Dolphin. Filter added,
  removed and changed files, verify contents and extract from either image.
  Paging and filtering reuse completed results while the comparison stays open.
- Utility reuses the open image when browsing, searching and moving between
  previews. Preview UTF-8 text files up to 256 KiB alongside photos.
- Filter search results by file or folder and page through large result sets.
- Test compression on a small sample before choosing a profile. Use Preview
  to measure the whole image.
- Check the last integrity result in Utility and Dolphin Properties. Manage
  previous results in Utility’s recent-image settings.
- Follow or cancel native creation and extraction jobs from Plasma and the tray.
- Drag selected files from Utility to Dolphin. Drop a folder onto Utility to
  create an image, or drop an image to open it. See the selection count and size.
- Remember the last extraction folder in Dolphin and native Utility if you
  choose. When it is slow or unavailable, the picker opens beside the image.

## 1.2.0

- Show file counts, input reads, image writes and a provisional compression
  ratio while creating or measuring an image. Totals appear after scanning.

- Preview JPEG and PNG photos from the Utility Files tab without mounting an
  image. Step through photos in the current folder or search results and extract
  an individual photo from the preview.

## 1.1.1

- Keep the two newest companion releases per KDE Linux image, preserving active
  and pending boot selections during cleanup.

- Refuse to overwrite an existing package staging directory.
- Validate integrity-check arguments and preserve CLI option values.
- Improve archive search feedback, file browsing and lock handling.

## 1.1.0

- Open images directly in Dolphin from Utility, including paths with spaces or
  non-ASCII characters, and show launch failures in the window.
- Keep an open Dolphin image menu in sync when the tray restarts or recovers
  mount state. Resolve mount actions when clicked.
- Add a native Dolphin thumbnail provider for consistent DwarFS image previews.
- Use KDE's portal folder picker in AppImage so it shares Dolphin's Places, and
  preserve the selected folder name when the picker returns a trailing slash.
- Keep AppImage libraries out of host programs when opening extracted folders
  and web links.
- Add an exact-image KDE Linux companion preview with authenticated installation,
  future-image staging, update-readiness checks and explicit OS rollback.
  Compatibility depends on a separately qualified companion for the OS image.
- Restrict KDE Linux administrator-operation locks to root, including locks
  created by earlier installer candidates.
- Fedora ARM64 remains a preview pending native Plasma verification.

## 1.0.0

- Support measured creation previews in Flatpak document-portal folders while
  preserving live-preview locking and abandoned-preview cleanup.

- Add standalone Wayland Flatpak and AppImage downloads for DwarFS Utility,
  with creation, browsing, search, integrity checks and extraction. Desktop
  integration and mounting continue to require the native package.
- Add a native KDE neon User Edition package for its Ubuntu 24.04 base.

- Remove unmounted images from Dolphin Places before reporting completion,
  recover stale app entries after tray restarts, and preserve personal bookmarks.
- Fedora ARM64 packages are a preview pending native Plasma verification.
- Search filenames across an unmounted image in DwarFS Utility, then reveal
  or extract a selected result.
- Give clearer recovery instructions for unavailable images, full extraction
  destinations and systems without FUSE.
- Make Dolphin open images through the mount opener on Debian and accept the
  first mount while the tray is finishing its initial refresh.
- Apply Dolphin copy permissions before replacing a destination so a
  permission failure leaves the existing file intact.
- Keep DwarFS Utility responsive while recent image history migrates or
  another process holds the settings lock.
- Add DwarFS Utility to the desktop application catalog and document the
  CLI, settings and upstream image compatibility policy.

## 0.14.1

- Updated the bundled DwarFS engine to 0.15.10, including fixes for extraction
  memory use on sparse images and cleanup when closing an archive fails.
- Kept existing DwarFS image compatibility and selected-directory extraction.

## 0.14.0

- Kept mount status consistent across Utility, Dolphin and the command line,
  including recovery when the tray restarts or a status request cannot complete.
- Made cancellation and mount-service checks responsive, preserved completed
  results during late cancellation, and cleaned up interrupted Dolphin copies.
- Improved browsing of large images with targeted metadata queries, a bounded
  listing cache and a lighter file-list model.
- Validated stored filenames on every extraction path before writing files,
  rejected options that change the requested operation, and preserved
  destination-conflict information for Dolphin's copy handling.

- Recovered interrupted mount registration after a tray restart and stopped
  transient mount launchers when the tray exits.
- Fixed unmounting after the source image is deleted, prevented default mount
  name collisions, and supported image filenames at the filesystem name limit.
- Refused to reuse a mounted image after its source file changes, preserving the
  existing volume and explaining when unmounting and mounting again is needed.

- Waited for owned worker cleanup before reporting completion, failure or
  cancellation, and distinguished a runtime crash from a failure to start.
- Required a real output file before offering creation success or Show in Folder.
- Fixed recent-history settings becoming stale after preference-file replacement,
  and preserved malformed preferences instead of silently rewriting them.
- Fixed Dolphin browsing through folders whose names end in `.dwarfs`, and
  invalidated cached listings when the source image changes.

- Shared recent-image history between Utility and the tray, with one recent
  limit and Off setting. Existing lists are merged automatically.
- Kept unavailable images visible with a Locate action, and preserved access to
  mounted volumes when their source image is moved or removed.
- Distinguished open images from recent history, added Show Image in Folder,
  and clarified that removing entries never deletes files or unmounts volumes.

- Unified progress, elapsed time, cancellation and results across image creation,
  extraction, integrity checks and checksums. Failures stay in the operation
  window with optional details.
- Let a measured creation preview become the finished image with one click,
  without recompressing it. Closing the preview discards the temporary image.
- Kept the tray responsive during its mount actions and removed misleading
  cancellation from mount-service requests. Mount timeouts now explain that the
  outcome is unconfirmed.

- Added a Files tab to DwarFS Utility for browsing image folders and extracting
  selected files or folders without mounting the image.
- Renamed Contents to Size Map and preserved the previously selected view.
- Added extraction cancellation and completion feedback, with a direct action
  to open the extracted folder. Extraction keeps the original folder paths and
  publishes into a new folder without overwriting an existing destination.

## 0.13.1 — 2026-11-15

- Aligned Utility and tray styling, improved theme contrast, and kept image
  details readable in smaller windows.
- Fixed image-creation cancellation leaving a worker running in the background.
  Cancellation now stops the owned processes and cleans up staged output before
  the job reports cancellation.
- Added Cancel to the image-creation progress window. User cancellation closes
  normally; genuine failures and timeouts remain visible as errors.

## 0.13.0 — 2026-11-14

- Added a Change Log tab to About, showing the release history offline.
- Added DwarFS Utility, a standalone Disk Utility-style workspace for inspecting,
  mounting, browsing, extracting, verifying and creating images using the same
  components as Dolphin and the tray, with an exact compression overview and a
  bounded Content Rings visualization of logical image contents.
- Added a toolbar About button to DwarFS Utility, aligned tray menu styling,
  corrected Breeze toolbar icons and fixed Contents clipping in short windows.
- Added application screenshots and a standalone-app introduction to the README.
- Added an Arch Linux package build and clean-install test, with checksummed
  parallel-hashmap headers and preserved source and license material.
- Made corresponding-source archives reproducible across distribution builds.
- Updated the Fedora package target to Fedora 45 and added native ARM64 package,
  installed-package and upstream reference-image CI coverage.
- Added a direct KIO copy-out path so Dolphin can publish files from a `dwarfs:`
  location without duplicating every byte through a temporary KIO transfer.

## 0.12.20 — 2026-10-16

Initial release.

### Desktop integration

- Added native Dolphin actions for creating, mounting, opening, extracting and
  checking DwarFS images.
- Added a DwarFS page to Dolphin's standard Properties dialog.
- Added read-only `dwarfs:` browsing, MIME identification, thumbnails and a
  compressed-disk file icon.
- Added a Plasma tray application that owns mount state and keeps mounted images
  visible in Dolphin Places.
- Added creation progress, completion summaries and visible mount progress.

### Creation and settings

- Added source-aware compression recommendations with four practical outcomes.
- Added one Advanced User preference for custom profiles and diagnostics.
- Added a profile editor covering the bundled DwarFS writer's supported options.
- Consolidated application defaults in the tray Settings window.
- Stopped creating adjacent `.meta.json` sidecars; older sidecars remain readable
  for their icon hint.

### Engine and packaging

- Introduced a C++/Qt backend and a private engine
  built from pinned DwarFS 0.15.7 source.
- Added Fedora 44, Debian 13 and Ubuntu 26.04 packages for x86-64.
- Included corresponding application source, pinned DwarFS source and license
  notices with release artifacts.
- Added package, real-image, D-Bus and KDE component tests on all supported
  distributions.

### Reliability and safety

- Added per-image locking and staged publication for created images, extracted
  files and checksum exports.
- Prevented overwrite operations from following output symlinks.
- Preserved existing destinations unless replacement is explicitly requested.
- Made extraction create and open a clearly named folder, refuse existing
  destinations, and publish only after successful completion.
- Kept mount paths and registry state inside the user's private runtime directory.

### Known limitations

- Images and mounted volumes are read-only.
- `dwarfs:` listings do not expose modification times.
- Mount control requires a graphical session with a D-Bus session bus and FUSE.
- Encryption, signing images and recovery parity are outside the project scope.

# Gravitino Pocket — first device build

Portrait SwiftUI interface using the desktop C++ transition player, mixer,
cue/loop resolver, FX, stem mixing, and tone-play processor. This is a development
build, not an App Store/TestFlight release.

## Use

1. Mac: right-click a ready transition → **Send to phone · QR…**. Prepare stems
   first if the transition uses them.
2. Phone: tap Scan. Keep both apps open and the Mac awake until import completes.
3. Tap **PERFORM**. Pause resumes buffered state; rewind returns to the authored
   transition start. Fine jog: bottom-left advances, top-right delays,
   0.2 ms per projected point, without pausing a playing deck.
4. **Tones** switches the lower wheels to a read-only scrolling piano roll.
   The viewfinder button hides import/status chrome for iOS screen recording.
   No microphone access is requested.
5. Imports remain available offline in the phone library. Finder file sharing
   also exposes the app's Documents directory for backup.

This first version performs individual transitions, ending at their authored
end. Full-song/set sequencing, bulk QR import, editing and resumable downloads
are deferred. New imports never overwrite an existing item.

## Data and transfer boundaries

`gravitino.mobile` version 1 is a separately versioned transport container, not
a changed `.transition` schema. It carries an unchanged recipe, both original
audio assets, exact effective BPM/anchor/canonical offset, cue/loop fallback
profiles, key-lock/trim context, and prepared stems for every required role.
The phone never analyzes or regrids imports. Export never writes desktop
sources, caches, permanent cues, recipes or catalog.

The exporter refuses changed audio/recipes and missing stems. The headless
exporter additionally refuses saved cache/catalog grid disagreement. Files are
copied into a new isolated temporary directory. A separate Swift helper serves
only that directory's fixed manifest asset list, never arbitrary paths.

QRs carry an expiring random 256-bit bearer capability over encrypted iroh plus
the sender endpoint and manifest SHA-256. Anyone with the QR can download until
expiry (20 minutes) or the share window closes. n0 relay/discovery services may
carry encrypted traffic; there is no hosted music library or Spotify dependency.
Connectivity still depends on both networks and relay availability.

Imports validate paths, sizes, counts and every SHA-256 before atomically moving
their private staging directory into the library. The C++ validator then checks
required capabilities and playback profiles before bounded decoding. Limits:
11 assets, 512 MiB per file, 2 GiB per transfer, 650 MiB decoded track/stem storage,
30 minutes per source. Unsupported/oversized packages fail clearly. Cancellation
cleans up only its incomplete staging directory. Keep imports in the foreground.

The dedicated audio producer uses the same external-clock TransitionPlayer
adapter as desktop editor/set rendering, splitting at action boundaries with a
128-frame maximum control cadence. AVAudioEngine drains a bounded PCM ring,
without locks/allocations in its callback. Headphone disconnection or audio
interruption pauses; the user explicitly resumes. No desktop hardware is touched.

## Build

Requires Xcode, CMake, Ninja, `uv`, `xcodegen` and Qt 6.10.1 macOS host tools.
Set `GRAVITINO_QT_HOST` for a non-default host-tools location. `mobile/build.sh`
downloads pinned Qt iOS qtbase into ignored build output, builds the shared core
and pinned libyaml 0.2.5, builds the iroh-ffi 1.1.0 transfer helper, generates the
native app project, and optionally signs it. No Qt Widgets, MIDI driver,
analysis workers, Demucs runtime, or desktop catalog ships on the phone.

```sh
GRAVITINO_SIGNING_TEAM=YOUR_TEAM bash mobile/build.sh
cmake --build build -j4
ctest --test-dir build --output-on-failure -j4
swift test --package-path mobile/Transfer --scratch-path build-mobile-transfer -c release
```

`build/gravitino-share` accompanies the desktop executable. The GUI owns its
lifetime; closing the QR dialog revokes its endpoint. The optional read-only
`gravitino-mobile-export RECIPE NEW_DIRECTORY [OUT_AUDIO IN_AUDIO]` uses confirmed
catalog matches and key-lock-on/centered-trim context. The GUI captures context
from matching loaded decks (otherwise key lock off and centered trim).

Generated projects, signing data, dependency binaries, imports, bearer invites
and build results are ignored. Never commit user audio or invite links.
Before distribution, review third-party licenses and fulfill Qt LGPL static-link
relinking/source obligations (or use a suitable commercial Qt license), plus
bundled library notices. This development build is not a distribution review.
Apple Personal Team profiles impose install limits and expire; reinstall/re-sign
when needed. A paid team/TestFlight is a later distribution option. Never delete
the user's other phone apps to bypass the free-profile limit.

## Verification

`test_mobile_package` uses synthetic audio: verifies unchanged sources and exact
grids/cues, refuses traversal/corruption, bounds decode, tests paused fine jog,
and compares mobile-runtime PCM with desktop playback including fractional
launch, loops, EQ and tone notes. Swift transfer tests guard invitation fields,
duplicate paths and size limits. The helper's `receive INVITE NEW_LIBRARY`
command exercises two real iroh endpoints. Camera scan, real-device listening,
screen-recorded audio and arbitrary WAN conditions also need hands-on checks;
a successful build is not proof of those.

On 2026-09-25, the physical iPhone 12 imported the 200 MB draft 4 package over
iroh using the invite URL (not the camera), then completed offline playback to
the authored end with 160 tone notes, a correct pause/resume clock, and zero
buffer underruns. App-only wheel/tone screenshots were inspected. No simulator
was used. `--device-check` is an explicit developer launch argument that briefly
plays an already-imported item and writes only app UI screenshots/diagnostics
under Documents/DeviceChecks; normal launches never run it.

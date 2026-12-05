# Gravitino Architecture

Read this before touching code. The interfaces in `src/*/... .h` marked
`// PINNED INTERFACE` are the contracts between modules — change them only by
updating this doc and every consumer in the same commit.

## The one invariant that makes everything work

**Every control action flows through the ControlBus** (`src/control/ControlBus.h`).

UI knob turned, FLX4 fader moved, transition replay tick — all of them emit the
same `ControlEvent {deck, ControlId, value}` onto the bus. Consumers (audio
engine, UI mirrors, MIDI LED feedback, transition recorder) subscribe to the bus.

This is what makes transition record/replay trivial and lossless:
- **Recording** = subscribing to the bus and timestamping events in *beats*.
- **Replay** = a beat-clock scheduler emitting the same events back onto the bus.
- Tutorial mode = replaying events as *prompts* (UI/LED hints) instead of actions,
  scoring the human's live events against the recording.

Never let a module reach around the bus to poke the audio engine directly
(exception: high-rate audio-thread-internal state like the render position).

## Modules

### iPhone companion

`mobile/App` is a portrait SwiftUI surface. `src/mobile/MobileRuntime` owns a
dedicated private playback thread and uses the existing ControlBus, setup,
TransitionPlayer external clock and DSP; AVAudioEngine only drains a bounded
lock-free PCM ring. There is no second Swift scheduler. `TrackAudio.cpp` extracts
the existing decoder/hash/waveform helpers from TrackData.cpp; desktop analysis
is unchanged. Mobile imports use exact saved grids, never new beat analysis.

`MobilePackage` exports copies into an isolated temporary directory. Its
separately versioned manifest carries byte hashes, effective grids, canonical
offsets, playback context, required stems and legacy cue/loop fallback data;
the recipe is copied byte-for-byte. `MobileShareDialog` owns a native Swift iroh
helper; closing its window revokes a 20-minute capability. Imports enforce
size/path/hash/capability checks and commit atomically to an offline library.
No source audio, recipe, cache or catalog is modified. See `mobile/README.md`
for build/signing, protocol limits, verification and deferred bulk/set playback.

### Desktop modules

```
src/control/      ControlBus, ControlId enum, ControlEvent      (pure, no deps)
src/audio/        AudioEngine (miniaudio device), Deck, Mixer   (depends: control)
src/analysis/     TrackData decode, BeatAnalyzer, Metadata      (depends: -)
src/library/      TrackLibrary, SongCatalog, TransitionStore    (depends: analysis)
src/transitions/  typed model, YAML/legacy readers, Recorder,
                  Player                                        (depends: control, analysis)
src/midi/         MidiEngine (RtMidi), Flx4Mapping, LEDs        (depends: control)
src/ipc/          LocalServer, bounded local JSON-RPC          (depends: Qt Core/Network)
src/ui/           MainWindow, DeckWidget, MixerWidget,
                  LibraryWidget, TransitionPanel, typed visual
                  TransitionEditor                              (depends: everything)
src/app/          main.cpp wiring, --selftest harness
third_party/      miniaudio.h (vendored)
```

GUI startup takes a per-user `QLockFile` before constructing `AudioEngine`.
Only one Gravitino GUI process may own a CoreAudio stream at a time; headless
`--selftest` runs before that guard and remains independently runnable.
The `--set-builder`, `--check-set` and `--render-set` utilities also run before
the guard: none opens an audio device or takes the live editor MASTER lease.

After QApplication construction, `QtAccessibilityWorkaround.mm` installs a
process-local compatibility repair for Cocoa on Qt 6.11.0/6.11.1 only. Qt's
synthesized table rows, columns and placeholder cells borrow the table's
accessibility ID, but these releases remove that ID when disposing them.
This can recursively destroy a table/cell during a proxy layout refresh
(`QAccessibleCache::deleteInterface`), including the playing-FROM timer.
The repair checks the runtime version, Objective-C ivar layout and native-only
cache-eviction symbol, then guards the two native cleanup methods. Synthesized
elements never remove their borrowed table ID. Retiring real Cocoa cells evicts
only their native representation through `removeAccessibleElement`, not their
Qt interface: `QAccessibleTable` still owns/references those IDs during search
filter row removals. Native identity checks avoid evicting newer replacements;
Qt remains responsible for deleting interfaces on row removal/reset/destruction.
The compatibility target requires matching Qt GuiPrivate headers. Its one
non-public eviction method is resolved only on the reviewed runtime, before any
hooks are installed; no private cache layout is read or written.
It neither disables accessibility nor changes sorting/model notifications,
and does not modify the installed Qt libraries. Offscreen/other Qt versions
are untouched. Review/remove this narrow workaround when upgrading Qt; do not
blindly widen its version gate. The relevant upstream implementation is
[Qt's Cocoa accessibility element](https://code.qt.io/cgit/qt/qtbase.git/tree/src/plugins/platforms/cocoa/qcocoaaccessibilityelement.mm?h=v6.11.1).
`test_library_accessibility_native` exercises the native bridge with temporary
fixtures (requires a macOS GUI session), including explicit autorelease-pool
draining after native placeholders become real cells, repeated text searches,
hidden-tab filtering and final cell-ID cleanup. Merely calling processEvents
can leave native rows pending in an outer pool and miss the search crash. The
offscreen counterpart alone cannot catch this bug.
Its explicit `--native --unpatched` diagnostic mode reproduces
the old failure and must not be used as a passing test.

Qt is used in: library, ui, app, and for signals in ControlBus (QObject).
audio/analysis/transitions core logic must stay Qt-light (QString/QObject OK,
no widgets) so they stay testable headless.

## Threading model

- **Audio thread** (miniaudio callback): lock-free. Reads deck/mixer parameters
  from `std::atomic<float>` members. Never allocates, never takes the GUI mutex.
- **GUI thread**: widgets and live ControlBus dispatch (Qt signals, direct
  connections). Private renderers own independent buses/engines/players on
  their workers; never move or invoke live widget objects on those threads.
- **Track replacement**: `Deck::loadTrack()` closes the render gate, drains
  any active callback, clears the old PCM/stems/FX state, publishes the new
  source, and returns stopped at frame zero. It must never crossfade or layer
  the old source with the replacement. All four stem levels reset to unity on
  that deck, so an old mute/solo cannot leak into the next song. The other deck,
  EQ/faders and permanent cue metadata are unchanged. Attaching prepared stems
  does not reset levels; authored transition setup may restore its own levels.
- **Transition-editor preview**: `TransitionPreview` owns a dedicated producer
  thread and constructs/destroys its private ControlBus, two-deck AudioEngine
  and TransitionPlayer there. The shared external-clock player advances with
  rendered samples, clipping blocks at authored events, cursor and end. The
  worker fills a bounded stereo ring (64 ms target), independent of GUI timers
  and analysis pools. Commands use a producer-side queue; callback reads only
  PCM/timestamps and atomics, never that queue's mutex. Underruns are counted;
  a deliberately short final callback is not starvation. While its exclusive
  preview lease is held, the live callback reads that ring into the selected
  preparation output (and MASTER unless occupied by the live program) and
  neither renders nor advances the live decks. All live ControlBus origins and
  deck-loading UI are blocked for the lease. Lease release drains any
  in-flight callback before the private source can be destroyed. The callback
  remains allocation- and lock-free; preview bypasses the live master tap.
  Release/drain the lease before stop/join/reset/destruction. Playback context
  is captured on the GUI before handoff; the worker never reads live widgets
  or mutates the source engine. Preparation waits for exact cursor reconstruction
  and prefill before acquiring the lease. GUI presentation runs at 30 Hz using
  the consumed-audio timestamp, with cached human summaries and waveform tiles.
- **MIDI thread** (RtMidi callback): converts raw MIDI → ControlEvent, posts to
  GUI thread via queued signal. LEDs written directly from GUI thread.
- **Library analysis**: a GUI-owned pending/urgent queue feeds QtConcurrent
  workers. Three background jobs leave the fourth worker slot available for
  interactive loads; requests promote/deduplicate a pending row, or retry an
  error. Already-running work is not restarted. Additional urgent requests run
  before ordinary queued songs as capacity becomes available. Generation-scoped
  cancellation stops superseded scans; the library destructor cancels and joins
  its workers before QObject teardown. Results and throttled progress (at most
  10 Hz per worker plus stage changes) are delivered on the GUI thread.
- Transition Player runs on a GUI-thread QTimer (~5 ms) reading the master
  deck's beat position from the audio engine (atomic double).
  Its event-step implementation is also used by editor audition through the
  internal external-clock adapter in `TransitionPlayerExt.h`; preview no
  longer owns a second scheduler/dispatch implementation. The pinned player
  header adds private adapter friends only; public signals/arm remain unchanged.
  Player mode side-tables are thread-local; every player must remain on its
  construction thread. Normal live Perform/Tutorial still use their GUI timer;
  this editor fix does not claim sample-identical live-device event timing.
- `Deck::loopWrappedSeconds()` is a read-only cumulative counter of source
  time skipped by actual forward loop wraps. Audio publishes it only after a
  successful position commit; seeks, scratches, and paused renders do not
  increment it. The player samples the counter before position, so PRIME can
  recognize an entry crossed between polls even if one or more loops have
  already wrapped back below the anchor. The counter is runtime-only.

## Audio pipeline (per render callback, 48 kHz stereo f32)

```
Deck A PCM ─▶ tempo/trim/EQ/filter/FX ─┬─▶ channel fader ─┐
                                      │                    ├─▶ xfader/limiter ─▶ MASTER 1/2
Deck B PCM ─▶ tempo/trim/EQ/filter/FX ─┤─▶ channel fader ─┘
                                      └─▶ selected PFL + master mix ─▶ PHONES 3/4
```

- Tracks are fully decoded to memory (`TrackData`, mono-summed peaks for UI +
  stereo f32 PCM). Miniaudio decodes MP3, FLAC, WAV, and AIFF into the engine's
  common 48 kHz stereo representation.
- Saved-loop retriggers retain fractional IN exactly. `Deck::seekSec` compares
  destination and loop bounds in frame coordinates to avoid a seconds round-trip
  falsely exiting at IN. Ordinary seeks outside the half-open loop still exit it.
- Tempo: ratio = targetBPM/trackBPM. With KEY LOCK off, linear-interpolation
  resampling changes pitch like a turntable. With it on, per-deck Signalsmith
  Stretch time-stretching preserves musical pitch; scratch remains direct.
  The pitch fader has persisted Serato-style ±8%, ±16%, and ±50% ranges;
  selecting a different range never changes the current ratio by itself.
  Each deck also has an editable playback BPM field. Enter or focus loss
  dispatches the exact requested BPM/native-BPM ratio through ControlBus as
  `Tempo` (engine limits 0.01..4, independent of the selected fader range).
  Escape cancels; invalid values restore the current tempo. UI polling retains
  in-progress text and never rounds the ratio on an unedited focus/blur. Track
  or native-grid replacement discards stale text. This changes playback only,
  without editing the native grid, anchor, hot cues or saved loops; preparation
  and live workspaces use their existing independent buses.
- Touch-gated platter scratching follows an atomic physical-position target
  using two sample-clock 6 ms smoothers (roughly 12 ms group delay). Sparse MIDI
  packets no longer become isolated callback-sized bursts separated by silence.
  Scratch-only 64-tap, speed-adaptive windowed-sinc resampling suppresses aliasing
  in both directions; lookup tables are constructed before audio starts, with
  no callback allocations or locks. Near-zero motion fades to silence and
  64-sample de-clicks bridge touch/release, including key-lock re-entry. Release
  commits the final hand position, even for packets arriving between callbacks.
  Seeks/reloads reset the smoothing state; active loops retain their clamp bounds.
  Untouched mouse-platter input is still 0.2 ms per projected pixel. While
  playing, it queues source-frame correction for an audio-owned 20 ms phase
  smoother, bounded to ±25% speed adjustment. It never seeks/re-primes key lock
  at each packet, pauses transport or changes the hardware touch path. The
  integrated correction preserves distance and reversals. Key lock uses the
  block's average correction; ordinary resampling integrates per sample. Paused
  input retains direct silent positioning; seeks, stops and reloads clear pending
  movement. Active playback still wraps loops normally. Jog-rim behavior and
  transition schemas are unchanged.
- EQ: RBJ biquad low-shelf 250 Hz / peak 1 kHz / high-shelf 4 kHz, ±26 dB with
  full-kill at slider bottom.
- Limiter: soft-clip tanh on master to avoid inter-deck clipping.
- Crossfader: the compact mixer has an **OFF** checkbox, checked on every
  launch. Bypass uses the existing equal-power center gains (no gain boost)
  and ignores mouse/MIDI crossfader moves; channel faders remain authoritative.
  `CrossfaderEnabled` is an appended, local-only ControlBus state control,
  excluded from capture, executable events and portable timeline validation.
  Enabling starts centered and independently arms MIDI pickup; disabling
  releases only that pickup gate and removes crossfader from hardware sync
  scoring. Editor preview copies this runtime context. No transition schema
  or user recipe is rewritten.
- Settings > Audio Output selects the persisted CoreAudio master device; the
  initial default follows macOS, so MacBook and Bluetooth speakers work.
  Selecting DDJ-FLX4 uses one four-channel stream (master 1/2, phones 3/4).
  Selecting another master device opens a second four-channel FLX4 stream and
  feeds only its phones 3/4 from a bounded lock-free cue ring. This prevents a
  second audio callback from advancing/rendering either deck again.
  `AudioEngine::refreshOutputDevices()` runs on a one-second GUI-thread timer
  after realtime output is requested, independent of MIDI connection. It
  resolves System Default to a concrete endpoint ID, follows default changes
  (including stereo/four-channel changes), and reopens stopped/interrupted or
  callback-stalled streams without reloading or rewinding decks. Notification
  callbacks only set atomics; no device lifecycle work occurs on CoreAudio's
  callback thread. A three-second heartbeat watchdog covers backends that
  continue reporting started after callbacks stop. An explicitly selected
  missing endpoint remains selected and silent until it returns; it does not
  fall back to speakers, including at launch. Failed manual switches restore
  the previous preference. Offline engines and intentional stopDevice() never
  initiate recovery. The same timer retries the secondary FLX4 stream even if
  CoreMIDI and CoreAudio enumerate at different times. The Audio Output menu includes
  a low-volume phones-only test tone for end-to-end channel 3/4 diagnosis.
  Channel CUE monitors the post-EQ/filter/FX, pre-fader deck signal, unaffected
  by channel faders or the crossfader. HEADPHONES MIX balances that PFL bus
  against master CUE. Without a connected FLX4, master output stays stereo and
  the UI reports that physical headphone cue is unavailable.

## Beatgrid & sync

`BeatAnalyzer` produces `{bpm, firstBeatSec}` — a *fixed-tempo* grid (fine for
electronic music; variable grids are a TODO). Beat position of a deck at sample
position `p` = `(p/rate - firstBeatSec) * bpm/60`. **BEAT SYNC** on either deck
or its FLX4 button matches that deck to the OTHER deck's current effective BPM
and phase-aligns to the nearest beat once. It does not start transport or make
a persistent master/follower lock. It uses the selected workspace's engine;
live and preparation decks cannot sync across workspaces. Both tracks need
valid grids and the exact ratio must fit the engine's 0.01..4 limits; the
selected physical fader range does not constrain sync.

The appended `ControlId::BeatSync` / `beat_sync` is a runtime gesture. Recorder
expands it into an explicit step `Tempo` ratio followed by phase-only
`TempoSync`, at the same beat, protecting sync taps from continuous-control
thinning/coalescing. BPM and tempo ratios retain full engine precision in new
recordings, including initial state. Historical `tempo_sync` events keep their
phase-only meaning; replay never derives a new ratio from a different live
deck state. UI tempo mirrors and MIDI pickup targets observe BeatSync's result.
Portable transitions address canonical arrangement beats. A
confirmed local catalog binding may add one constant offset to this analyzed
asset beat; legacy `.gvt` coordinates retain their historical asset-local
interpretation.

The library cache keeps the analyzer's latest BPM/anchor separately from the
effective beat grid and records whether that grid came from analysis, a user
edit, or a protected migration. Adding fingerprints, tags, or another derived
analysis field therefore performs a merge migration: an approved/legacy grid,
permanent hot cues, and saved loops survive unchanged while only the derived
fields refresh. Records predating the source marker are conservatively treated
as protected because they may contain manual work. The tempo candidate search
includes octave, 3:2, and 4:3 ratios so prominent pop subdivisions do not force
a harmonic BPM alias.

Cache reuse/preservation verifies audio identity independently of modification
time. `TrackData::decodedAudioSha256` and the optional same-named cache-v2 field
contain `gvpcm1:` plus a SHA-256 over a format-domain prefix and decoded
48 kHz stereo float32 samples in little-endian order. Only terminal stereo
frames of digital silence/subnormal decoder residue are excluded: MP3 tag edits
can change this inaudible end-padding. Leading/interior silence and every
normal-valued sample (even extremely quiet ones) remain exact and position-sensitive.
This does not alter playback PCM. It is local safety evidence,
not an encode-tolerant song fingerprint, and never enters `.transition` or `.gvt`.
An exact decoded match permits tag/timestamp changes while retaining the whole
effective grid, cues and saved loops and refreshing tags/file hash. Legacy caches
without PCM identity can use an exact asset-byte SHA; caches predating both
hashes are migrated only with unchanged timestamp, matching historical fingerprint
and exact decoded duration. A changed legacy file without sufficient evidence is
refused, not guessed safe from approximate structural similarity. Analysis-version
migrations preserve every existing effective grid, including automatic grids
that saved transitions may already reference; refreshed detector results remain
separate until the user explicitly changes the effective grid.

Different or unverifiable audio at an existing cached path is left unloaded with
a persistent error tooltip and a message on LOAD; the old cache and catalog entry
stay untouched. Restore the original audio or give a replacement its own filename
and review/bind its grid. Corrupt caches and failed verification/write/backups
also fail closed. Before any changed cache write (including manual setup edits),
the exact previous JSON bytes are atomically archived under
`~/.gravitino/cache/preserved/<path-hash>-<content-hash>.json`; duplicate snapshots
are reused, never overwritten with different contents. These are local backups,
not transition files. Writers are serialized and automatic refresh checks its
starting cache snapshot so it cannot overwrite a newer saved edit. A loaded deck
cannot save setup against a file whose timestamp has since changed: reload first.
Scans reject files whose timestamp/size changes during processing. No automatic
recovery is inferred from transition endpoint assumptions, so a newer intentional
downbeat correction is never replaced by an older recipe's reference downbeat.

## Library folder organization

`TrackLibrary` retains the actual scan root (not the common ancestor inferred
from songs) and a cached directory list, including empty nested folders. The
library sidebar exposes New folder, Rename folder, Move folder and bulk Move
songs. These are real filesystem moves within the scanned root, not virtual
playlists. Folders containing transition recipes, symlinks or hidden directories
cannot be moved; recipes and audio tags are never edited. External M3U playlists
and saved set-plan files are not rewritten; the destination dialog says so.

The always-visible **Unfiled** smart folder lists only audio whose immediate
parent is the scan root (normally ~/Music), including queued analysis. It excludes
every subfolder and outside-root imports; it is not a physical directory. Its
count/selection refresh on moves, imports and rescans, and it composes with search,
sorting and recommendations independently of the **Undone** transition-coverage
view. Selecting it also makes New folder create a directory at the library root.

Moves refuse overwrites, out-of-root paths, cross-volume moves and affected
active analysis (including superseded scan generations). Queued song paths may
change before analysis starts. The UI also refuses moves during playback,
transition activity, master recording, live routing, editor use, set exports or
stem jobs. Loaded, stopped `TrackData` objects retain their identity/PCM and get
the new file path; pending loads and the in-memory set queue are remapped.

Before any rename, saved JSON setup and the catalog are backed up under
`~/.gravitino/cache/library-moves/<timestamp-uuid>/`, with exact originals and a
manifest of source/destination paths. A cache migration changes only `path` and
its SHA-1 filename: BPM/downbeat, cues, loops, hashes and unknown fields survive.
Source caches remain available as recovery copies. Destination setup is reused
only with exact asset evidence or identical saved content. Catalog relocation
preserves song IDs, offsets and endpoint bindings, refusing externally changed
or invalid data; root extensions survive. On macOS exclusive same-volume
renames cannot replace an existing destination. Failed writes/renames roll back;
an unsuccessful rollback explicitly identifies the recovery backup. This is a
multi-file operation, not a crash-atomic filesystem transaction: after power
loss consult the manifest before deleting caches or rescanning replacement audio.
Transition reverse edges remain keyed by unchanged song IDs and recipes.

`test_library_folders` uses isolated fixtures for nested/empty directories, bulk
moves, exact grid/cue/loop preservation, cache collisions, rollback, active versus
queued analysis, temporary UI dialogs, and loaded-deck/selection continuity.

## Transition record/replay

### Explicit replacement-audio alignment

`AudioAlignmentDialog` is available from the song context menu and from each
portable transition endpoint. It imports/prioritizes the new file, displays
stacked band/PCM waveforms around editable landmarks, and provides private A/B
audition through an exclusive `AudioPreviewSource` lease. No live deck is
replaced. Editors, playback, recordings, stem jobs and live/export work must be
idle; the guard is checked again before audition and saving. Choosing a file
may create its normal analysis cache; Cancel never commits an alignment.

`calculateAudioAlignment` is pure: for the explicitly confirmed same arrangement,
the replacement inherits the reference's **effective** BPM, its local grid anchor
shifted by `replacementSeconds - referenceSeconds`, and its canonical offset.
Consequently every canonical beat, quantized local beat, cue, saved loop and
tone slice moves by one constant time offset with no detector-rounding drift.
The dialog's lower grid previews that result. Incompatible BPMs are refused,
but whole-song/remaining lengths need not match. Extra or shortened intros and
outros are allowed if all required audio remains present at the aligned offset.
One landmark and enough audio do not prove musical correspondence: the user
must audition/confirm that the music stays aligned throughout the transition
sections. Different structure within those sections needs a separate transition,
not nonlinear/time-warp remapping. Automatic identity/fingerprint matching is
unchanged; this is an explicit user-confirmed local replacement.

`AudioAlignmentCoverage` derives required original-source ranges for every
currently matching portable endpoint using the editor's transport trace (play,
pauses, cue gestures, loops, jumps and authored tempo). Tone-play source slices
are included separately. Unused pad definitions and paused positions are not
audio; existing silence beyond the original EOF is not fabricated. The resulting
ranges, shifted by the proposed constant offset, must fit the replacement to
within one decoded sample. Errors name the affected transition/role and exact
required/available seconds. This is an audio-coverage check, not an acoustic
identity detector. The UI caches source requirements while dragging, invalidates
on reference grid/store changes, and explains every disabled Save condition.
Save rechecks fresh requirements before writing anything. Projection work is
bounded and overly large/unsupported timelines fail with an explicit explanation.

`TrackLibrary::alignReplacement` verifies both current file hashes, effective
saved grids and catalog freshness, then writes only the replacement's grid and
local canonical binding. It preserves permanent cue/loop seconds and unknown
cache fields. Prior cache bytes go to `cache/preserved`; the catalog is backed up
under `alignment-backups` beside the catalog. The two files commit individually
with QSaveFile; a catalog error restores the exact prior replacement cache.
No audio or transition file is rewritten, renamed or removed. Conflicting
existing transition bindings are refused. All currently matching portable
endpoints receive confirmed local bindings; original and replacement remain
selectable assets. Newly imported recipes still require matching/confirmation.
`alignment` provenance survives catalog registration, and catalog profiles/set
exports retain the effective replacement grid and `isAlignedReplacement` flag.
Scanning a library root includes its explicitly aligned assets outside that root
(e.g. Downloads), provided their files still exist. It does not import unrelated
catalog songs or move/copy the replacement. The saved path must remain available.
Legacy `.gvt` matching refuses manually aligned replacements rather than silently
extending historical asset-local bindings; use the existing portable conversion.
Replacement stems are prepared through the usual per-audio-fingerprint cache.

Transition-list playing-FROM priority uses `TransitionStore::matchesEndpoint`,
the same confirmed canonical-song matching as deck loading/preflight. It must
not regress to fingerprint-only `matchTrack`: alternate encodes intentionally
have different fingerprints. The proxy's refresh key includes file path and
song identity, plus a model binding revision so alignment takes effect without
reloading the playing deck. Ordinary analysis progress does not force a re-sort.

Right-click a transition → **Default audio…** selects outgoing/incoming files
independently. The local catalog's optional `preferredAssets` map stores paths
under `transition-id:outgoing|incoming`, outside portable recipes and cue/grid
caches. `TransitionStore::setPreferredAssets` revalidates compatibility; the
catalog checks current disk state and writes both preferences atomically.
Folder relocation updates preference paths in the same catalog commit. Missing
or incompatible preferences never authorize a new match; the dialog explains
unavailable defaults and offers Ask to clear them. Cancel writes nothing.

Library loading honors a compatible available default before prompting, but
always retains a compatible playing outgoing deck. Editor resolution prioritizes
the chosen default's analysis and waits for it instead of silently auditioning
another ready encode. Set planning honors defaults only without explicit asset
choices; conflicting defaults for a shared middle song still require a choice.
Changing preferences never retargets already loaded/playing audio or rewrites
transition documents. No public format/version or matching-evidence change.

Regression coverage: `test_audio_alignment` uses disposable audio/catalog/cache
fixtures only, tests fractional/negative coordinates, quantize phase, live/editor
setup and loop timing, longer/shorter endings, missing required sections,
delayed launches, repeated/exit loops, jumps/tempo and tone slices,
set-export profiles, A/B leases, zoom/scroll, Cancel,
byte-identical original caches/recipes, preserved permanent cues/loops, backups,
rollback and stale-file/grid/catalog refusal. Never run a real library transplant
as an agent smoke test without the user's explicit choice of files/landmarks.

Main-window transport shortcuts (`E/I` play/pause, `W/R` and `U/O` ±8 beats)
dispatch UI-origin events to the **visible** workspace's ControlBus, preserving
recording, normal live takeover, beat-jump clamping and preparation isolation.
They are non-repeating and ignored for modifiers, text/spin/combo editing,
popups, dialogs, non-main windows and exclusive editor preview. No audio engine
or MIDI mapping changes are involved. `DeckKeyboard.h` is the shared mapping for
input and deck tooltips. `ASDFZXCV` and `JKL;M,./` address pads 1–8 of each deck's
selected bank via `DeckWidget::triggerPerformancePad`, preserving semantic cue/
loop dispatch and recorded gesture hints. Real key-up releases the original pad
even after modifiers change; synthetic auto-repeat releases are ignored. PLAY
during a cue preview latches it, matching mouse/controller behavior. Keyboard-
owned holds are released when focus leaves the main performance surface (including
typing), the window deactivates/hides, the workspace changes or the app closes.
Bank/track changes clear stale ownership, and an already mouse/controller-held
pad is not claimed by the keyboard. `test_ui_layout` covers all sixteen pad keys,
transport, simultaneous holds/latching, recording, temporary cues, focus/modifier/
workspace/preview isolation and input-ownership cleanup.
Shift + a pad key is the sole modifier exception: in HOT CUE mode it requests
the existing guarded cue removal, with no audible gesture. Shifted punctuation
(`:<>?`) maps back to `;,./`; other pad banks (including temporary CUSTOM),
already-held pads, auto-repeat, typing and exclusive previews cannot clear cues.
Library search fields opt into `deckHotkeySearch`: the main-window event filter
lets Escape return focus to the performance surface and clears search focus on
outside mouse presses, including controls with `NoFocus`. Search text/filter
is preserved, clicks still reach their targets, and clicks within the search
(including its clear button), other windows and modal/popups are unaffected.

`TransitionStore` watches both supported extensions and the library directory,
debounces file events (including atomic replacement saves), and uses a two-second
metadata fallback. Content hashes avoid reparsing unchanged recipes and needless
model resets. `aboutToChange` precedes vector replacement, then `changed` refreshes
the library/graph. Invalid updated files are excluded rather than launching an old
cached recipe. TransitionPanel owns copies, not pointers into the store, and defers
its refresh while armed/running until finish/abort. Editor preview already owns its
take; live reload never changes that audio graph. A clean idle editor reloads saved
changes, preserving the cursor; dirty/staged edits, focused fields and active or
paused audition defer to the explicit **Reload Saved** action with confirmation.
Save-time conflict detection remains in place. None of this writes source recipes.

Canonical coordinates and the local grid's downbeat phase are distinct: a local
asset may carry a fractional `canonicalBeatOffset`. Timeline/sample-editor grids
draw the actual local beat lines at that offset (including four-beat emphasis),
not fabricated integer canonical lines. An explicitly approved local anchor change
can preserve every canonical source timestamp by changing the catalog offset by
the same beat delta. Never perform that user-data repair implicitly.

See `docs/TRANSITION_FORMAT.md` for the file format. Runtime flow:

1. User loads track A (playing) and track B, arms **Record Transition**.
2. Recorder notes the *anchor*: beat position in A when recording starts, and
   the first beat position at which B is playing. It also captures a complete
   role-based pre-transition snapshot: both decks' transport/cue, tempo,
   channel/EQ/filter, loop, FX and stem state. TRIM and crossfader are
   deliberately excluded because input gain and master blending remain live
   DJ state.
3. Every executable transition ControlEvent is logged with a timestamp in
   **beats relative to anchor** (master-deck beats). Beats, not seconds — so a
   transition recorded at 120 BPM replays correctly at 128. Crossfader, trim,
   jog, browsing, and monitor-only input are filtered at capture. When a
   performance pad caused the audible event,
   the recorder also stores an optional physical input hint. Replay
   remains state-based; Tutorial can therefore say “CUSTOM pad 3” instead of
   misleadingly reducing the gesture to its resulting `play` event.
4. Stop recording → capture the exact authored completion beat,
   normalize/thin continuous streams → save a typed v1 YAML
   `.transition`. Semantic hot cues and saved loops (canonical IN/OUT beats)
   are allocated together into an isolated temporary CUSTOM bank without
   changing permanent per-track cues or loop slots. The deck's CUSTOM selector
   explicitly distinguishes NORMAL (editable track loops/custom audio) from
   TRANSITION (protected temporary slots). Bank selection changes pad display,
   input routing, and LEDs, not replay's isolated slots. Held pads are released
   through their original bank before switching, and routine transition-bank
   refreshes preserve the user's choice.
5. Replay: user loads the same pair (confirmed catalog binding, encode-tolerant
   structural fingerprint, checked recording ID, or explicit manual confirmation), picks
   a transition, then uses **Perform** to reconstruct the recorded pre-state
   and roll from the anchor, or **Prime** to prepare it while retaining A's live
   position and wait for A to cross the anchor. The player reasserts incoming
   transport at that boundary, then fires events on schedule with linear/
   s-curve interpolation between sparse values.
   Waiting is seeded afresh on every arm, including retries after setup
   failures. Actual audio loop-wrap distance bridges otherwise-missed entry
   crossings; a backward seek alone never counts as a wrap or starts replay.
6. `MidiEngine` keeps a shadow for every absolute musical control: last
   physical value/known state, current software truth, and independent pickup
   state. Perform records which executable controls setup/replay changed and
   arms pickup for those controls afterward. Manual FREEZE HW is separate: it
   keeps observing physical tempo, channel fader, trim, EQ, filter, FX wet, and
   crossfader values while preventing only those inputs from reaching audio;
   buttons, pads, transport, loading, and browsing stay live. Unfreezing arms
   every mismatched or unknown absolute control. Each control regains authority
   only after reaching software, and its crossing packet is consumed, so one
   knob never waits for another and no pickup creates an audible jump.

The top workspace is `Deck A | compact FLX4 mixer | Deck B`; the centered mixer
starts below the overview-waveform baseline, followed by the full-width detail
waveform. Each deck includes a position-driven rotating platter and a
two-decimal canonical beat counter. A mouse drag is projected onto a diagonal
axis: bottom-left moves forward, top-right moves backward, and perpendicular
motion is ignored. Each projected pixel sends 0.02 `PlatterScratch` tick
(0.2 ms) without `PlatterTouch`, selecting the engine's direct
position-adjustment path
without changing PLAY state. Pointer deltas are incremental, so direction can
reverse within a gesture while the disc rotation continues to follow actual
track position. Mouse-wheel input on that same platter sends one scratch tick
per 120 angle units (10 ms per notch); trackpad pixel deltas take precedence
and use the drag's 0.2 ms/pixel sensitivity. Down/right moves forward and
up/left backward along the dominant axis. Fractional deltas are retained;
zero input or an empty/disabled deck does nothing. Scrolling uses ControlBus
without platter touch, preserving stopped positioning and smooth running
transport. The FLX4's touch-gated mapping is unchanged. Transient pad-bank
feedback is fixed-height, horizontally ignored, and elided with its full text
in a tooltip, so long CUSTOM help cannot alter the deck's width. A mapped
HOT CUE pad also remains held while dragged to PLAY; dropping there dispatches
PLAY before releasing the cue, reusing the engine's hardware latch semantics.
TUTOR VIEW is persistent UI state, not a replay command: opening it
does not change either of those upper regions. In the lower workspace it adds a
large virtual FLX4 at left and narrows only the stacked transition controls,
event sequence, and library at right. The library remains independently
showable through a permanent status-bar toggle immediately left of the
controller connection text; transient messages cannot cover it. Event Sequence
opens in Human mode: independent role/control streams become start-to-end actions,
overlapping outgoing/incoming moves share a two-lane row, and common hot-cue
launch gestures become one instruction. Portable launch recognition follows
the semantic cue ID and its allocated temporary pad, so mixer and other-deck
events may interleave without splitting the gesture. Human mode also defaults
to showing every condensed action start as a labeled cue on the relevant
deck's overview and zoomed waveforms; a header checkbox can hide them. Raw
mode retains the prior recorded event table; both views derive from the same
typed timeline and never alter serialized checkpoints.
Both preparation and live-queue mixers have a hardware-state strip, with
SHOW HW enabled on every launch. Show/freeze choices stay synchronized across
the two strips; refresh uses the controller's currently selected workspace,
and physical overlays follow that workspace's deck and mixer widgets. It distinguishes
SYNC, MISMATCH, PARTIAL/UNKNOWN, and FROZEN; the SHOW HW checkbox adds cyan
last-reported physical markers/tooltips, GET HW STATE refreshes the MIDI
connection and reports snapshot completeness, while FREEZE HW explicitly decouples absolute
hardware from authoritative software. Freeze is session-only, survives
controller hot-plugging, blocks Tutor View, and cannot be enabled while Tutor
View is open.
All three hardware-state controls are disabled while no controller is
connected. The virtual FLX4 transport follows the physical vertical stack on
both decks: a small SHIFT button above CUE above the larger PLAY/PAUSE button.
There is no invented VINYL-mode button because the FLX4 surface does not have
one.
The Library's Transitions tab keeps legacy and portable files as distinct rows
and exposes independent `.gvt` and `.transition` checkboxes. Portable files are
shown by default; legacy `.gvt` rows are opt-in so converted counterparts do
not clutter normal use. This makes migration comparisons available without
hiding the legacy source. `--convert-transitions` creates only missing portable
counterparts and is safe to run repeatedly. The crate sidebar also includes an
automatic **Undone** smart folder: once a track is analyzed, it appears there
only when the catalog's rebuildable reverse graph has neither an incoming nor
outgoing transition for its canonical song identity. Transition reloads and
track-analysis completion refresh this coverage without touching audio tags.
Each song's Status cell paints an analysis progress bar, including empty
**Queued · 0%** tracks. `TrackLibrary::prioritizeAnalysis(row)` is the shared
path for mouse/double-click/hardware LOAD requests. Internal progress callbacks
report decoding, waveform, fingerprint, BPM and key stages; the model exposes
fraction/active/error roles without changing the six table columns. Fractions
are monotonically weighted work estimates, not a remaining-time prediction;
100% is published after successful library registration; deferred long recordings
show plain "not loaded" status without a progress bar. Cache hits report
only decoding/waveform work. Decoding measures compressed-file read position
through the same miniaudio decoder rather than querying MP3 frame length (which
can decode the entire file again). PCM parity with the original file reader is
tested across supported formats, VBR MP3 and missing-length-header MP3.

LOAD stays available for queued tracks on stopped decks. `LibraryWidget` keeps
one pending path per deck and automatically loads that exact song once ready,
even if the table has since been searched or sorted. It does not start playback.
A newer load replaces that request; playing/changed decks, disabled live UI,
an exclusive editor preview lease, or a library reset cancel it. Worker errors
clear the pending load and expose a retryable diagnostic. Background failures
remain visible in the row tooltip. Permanent grids, hot cues/saved loops,
transition files, catalog matching rules and cache schema are unchanged.
Directory discovery remains synchronous. Recordings strictly longer than
600 seconds now stay metadata-only during background scanning and import.
Workers check unchanged-cache duration or TagLib header duration before decoding;
unrecognized headers fall back to analysis but long background results are
immediately released. Explicit `prioritizeAnalysis`/LOAD requests hydrate them
through the existing verified analyzer, including requests arriving during a
background header check. Exactly 600 seconds remains eligible for background
loading. Deferred rows remain searchable/sortable with cached metadata, and
`trackAt` returns null until their PCM is ready; `profileAt` remains a discovery
hint. Deferred/reloaded rows count once toward scan progress. Ordinary short
tracks still load in full; this change is not a general bounded audio cache.

Reopening the same normalized library root uses an incremental path scan:
existing rows, decoded TrackData, deferred long recordings, errors and in-flight
requests remain intact; only unseen paths are inserted and queued. This emits
row insertions instead of a model reset, preserving selection and pending LOAD.
It does not automatically reanalyze replaced files or remove missing paths.
Choosing a different root retains the generation-cancelled full replacement.

`TrackLibrary::setAutoLoadingPaused(bool)` / `autoLoadingPaused()` control a
GUI-thread session preference that starts paused before the first scan on every
launch. Resume applies only to this session; the old persisted
`library/autoLoadingPaused` value is ignored. The Library's
**Pause auto loading** / **Resume auto loading**
button follows `autoLoadingPausedChanged(bool)`. Pausing cooperatively cancels
only background jobs at progress checkpoints and suspends queued scan/import
work. Completed audio stays available and explicit LOAD/transition requests
still dispatch. Per-job cancellation tokens suppress stale progress/results;
cancelled rows requeue without failure or completion counts, including a LOAD
that arrives during cancellation. Resume starts unfinished background work.
No audio-thread controls or existing playback are changed by pausing.

`TrackLibrary::clearLongAudioFromRam()` is a GUI-thread library-management API,
returning cleared/in-use counts and bytes released. The Library's **Clear long
audio from RAM** button calls it and reports the result. Only uniquely owned
long TrackData buffers are released; any shared owner (including a stopped or
playing deck, editor or worker) protects the object. PCM and overview capacity
are released without a large copy. The same object becomes a metadata profile,
preserving its exact grid, identity, cues and loops. Deferred rows do not reload
until explicitly requested. No audio callback mutations, cache/catalog writes,
recipe edits or audio-file deletions occur during eviction.

Transition selection uses `TrackLibrary::profileAt` / `SongCatalog::assetProfile`
to resolve already-catalogued endpoints before their PCM is ready. These cached
profiles are identity hints, never playback-ready tracks. Clicking an edge
prioritizes both songs and stages an owned recipe snapshot; neither stopped
deck is replaced until both decoded tracks pass fresh endpoint matching.
Changed/playing decks, a newer selection, a library/store reset, disabled live
UI, or an editor lease cancel the pending pair. A matching playing outgoing
deck can be retained. The transition table's Status column reports OUT/IN
analysis progress, errors or missing matches, then Ready (2/2 songs); this is
audio-analysis readiness, not a promise that optional stems are prepared.
Status text is cached: `TransitionStatusCache` holds endpoint/asset matches,
and a GUI timer resolves pending identity checks in at most 4 ms batches,
yielding for 16 ms timer intervals. Progress-only notifications do not rematch
songs. Changes to one analyzed profile invalidate only that asset; confirmed
bindings are compared through `TransitionStore::endpointSongBinding`, including
its legacy-ID fallback. Recipe reloads and library resets discard stale row
references; imports append new candidates. Dirty status text is coalesced at
100 ms and emits explicit changed roles only when its text actually changes.
Transition search uses a separate descriptive-text role (titles, artists,
transition name and BPM), never analysis status. Do not perform library-wide
fingerprint matching in model `data()`, filter, or paint paths: that previously
made hidden transition filtering starve the UI while searching for a song.

Library sorting uses typed model roles: BPM and duration compare numerically,
while Camelot keys compare by their numeric wheel position and A/B suffix.
The Library page's default-on **Recommended** mode is a view-only priority
layer over that chosen sort. While either deck is playing, candidates matching
the exact Camelot code and a native BPM within an inclusive +/-10 range form
the first tier; BPM-only matches form the second; all other songs retain the
normal third tier. A candidate already loaded on a playing deck is not treated
as its own recommendation. With two playing decks, its best result against
either is used. The user's selected column and direction remain the secondary
order inside every tier, and the delegate draws boundaries only where adjacent
visible tiers change. Disabling Recommended, or having no playing deck,
restores the ungrouped sort. The transition edge list uses the same boundary
treatment between its pinned playing-FROM group and other edges.
A Graph button immediately left of New opens a separate force-directed set
planner. Canonical endpoint identities become labeled song nodes and logical
transitions become directed edges labeled with their transition names; a
legacy source and its converted portable counterpart share one logical edge.
Edge names are small, faint captions without boxes, leaving song titles and
route highlights visually dominant. Light pairwise repulsion, edge
springs, center gravity, node dragging, panning, and zooming keep the graph
organizable. Hover computes and highlights the longest-duration feasible simple
route, excluding repeated songs so cycles remain finite and excluding a next
edge when its outgoing anchor has already passed at the carried arrival beat.
The estimate starts at the source asset's beginning, uses native BPM for the
music between transitions, uses each edge's authored end beat/master BPM for
the overlap, carries the incoming launch position into the next song, and
includes the final song's remaining duration.
Songs currently loaded on Deck A and Deck B retain cyan and magenta outer
highlights, respectively, with explicit A/B badges. The graph polls the two
live deck track identities while its window is open, so direct loads, replay
loads, and controller-driven loads all update without coupling the audio engine
to graph UI signals. These deck markers remain visible underneath the separate
hover-route treatment.
During Perform and Tutorial, every positive-duration row receives a faint cyan
track whose maximum width is normalized against the longest gap in the current
Human or Raw sequence. Only the active row fills, reaching its track end at the
next distinct action beat. A derived, non-actionable beat-zero “Transition
starts” row provides the first countdown interval; simultaneous actions do not
create fake intervals. Neither the marker nor its progress is written to
`.transition` or legacy `.gvt`.
The full-size Transition Editor is the creation/editing surface for the same
typed model consumed by replay. A single undoable working copy drives two
waveforms, an action lane, independent `(role, control)` automation lanes,
semantic cue/loop and initial-state inspectors, and an advanced safe-YAML
view. Timeline points, cue markers, loop edges, labels, and the explicit END
marker are directly draggable; grid snapping never changes stored precision.
The inspector uses a persistent section selector, not an overflowing tab strip,
with Tempo / Setup, Cues / Loops and All fields shortcuts. Initial State exposes
incoming playback BPM/ratio directly; Cues / Loops exposes the selected start,
end and calculated repeat length without horizontally scrolling the table.
The toolbar and Cues / Loops `+ Loop…` entry points open one creation dialog:
song, transition start, source IN, repeat length presets and transition duration.
Source IN follows the transport trace by default (including cue jumps and
earlier loops), with an explicit manual override. Scheduled creation adds the
transition-owned definition and Loop Exit in one Undo command. Default Jump to
Loop IN schedules Stop/press/Play/release at one beat: the stopped loop pad seeks
exactly to IN and PLAY latches it. Explicit arm mode uses press/release without
seeking a playing song; only stopped/held-preview decks receive PLAY. Trace
positions expose preview state solely for this authoring decision. The dialog
preflights format/slot/source bounds, explains existing transport interruptions
and end extension, and offers definition-only creation. Cancel writes nothing;
only the editor's normal Save persists the result. No permanent song setup changes.
The Loop sequence inspector derives chronological stages from transport, including
active bounds, armed approach, held preview and stopped state. Its at-time length
and exit buttons append ordinary ControlBus timeline actions as one Undo edit.
Add loop prevents unacknowledged same-deck replacement and rejects intervening
transport actions; After last loop and Until next action supply safe boundaries.
Generated exits sort before existing actions at the same beat so adjacent loops
survive. Loop stages and conflict checks are editor projections, not serialized
ownership of Loop Exit (which always affects the deck's current loop).
Numbers in these controls, editable tables and YAML use shortest round-trippable
decimals, retaining full double precision. `TransitionFieldsEditor` builds a searchable typed tree from
`transitionDocumentFields`, the same structured root used by YAML serialization.
It exposes every saved field, including unknown mappings, arrays, metadata and
extensions; format/version are visible but read-only. Compatibility crossfader
fields are visible only as inert data here, not restored to playback controls.
Field changes are staged, validated with the existing safe parser, then applied
as one document/Undo operation. Preview and Save first apply a valid field draft;
concurrent document edits block stale draft application. Leaving offers an
explicit apply/discard/cancel choice. Only Save writes the transition, and
identity/endpoint changes still require Save As. Endpoint edits and Undo/Redo
re-resolve preview assets to avoid auditioning the previous endpoint's audio.
The visible OUT / SAMPLE and IN selectors distinguish two operations. A
compatible encode changes session-local audio only, verified through the same
catalog endpoint matcher as loading; it does not edit the recipe or defaults.
A different-song/entry substitution uses the widget-free `TransitionRetarget`
helper, shifts that endpoint's source coordinates by one constant beat offset
(anchor, initial positions, semantic/legacy cues, loops, outgoing tone slice and
vowel region), and rescales initial/timeline tempo ratios by old/new native BPM.
It preserves elapsed event/note timing, IDs, non-tempo controls and other-side
coordinates. The existing format validator rejects unsupported ratios instead
of clipping. Legacy files must first be saved as portable copies. No structural
or musical equivalence is inferred, and the chooser asks users to review the
slice/phrasing and audition the result.
Variant edits receive a new UUID, are undoable and force Save As; the original
bindings cannot resolve a different-song variant back onto its old source.
Endpoint-profile-scoped session choices feed both waveforms, the outgoing sampler
and the existing preview worker, including Undo/Redo. Switching stops preview
before replacing pointers and clears affected stems. Choosing an unready file
prioritizes library analysis. Paths distinguish duplicate titles, pending field
edits are protected, and Cancel does not mutate anything. Saving a new copy
records confirmed bindings/default assets only for its new UUID so reopening
uses the same files. Failure to persist those local choices is reported separately
from a successfully saved recipe. Recovery drafts keep the original source ID
as their lookup key even while a variant's UUID changes; local `editor_audio`
paths preserve validated ready choices. `GRAVITINO_DRAFTS_DIR` isolates draft tests.
Its stacked waveforms are projected through a derived per-deck transport trace
rather than a linear anchor offset. Audible loop passes therefore unroll on the
monotonic transition clock with repeated canonical beat grids and pass badges;
stopped spans stay dark and unused saved loops remain definition overlays. The
trace and repeat counts are editor data only and never change the serialized
transition. Plain wheel input scrolls vertically, Shift-wheel pans horizontally,
and Command-wheel zooms around the beat beneath the pointer. Native two-axis
trackpad movement retains both axes. Selecting a timeline event opens its exact Events
inspector and retains identity across chronological re-sorting. Placing the
playhead between events selects and centers the next executable action; the
same selection follows preview playback, while compatibility-only crossfader
rows stay hidden. Deleting an automation point selects the next point in its
own `(role, control)` lane, or the previous point in that lane at the end; an
empty lane clears selection instead of targeting another knob/deck. Discrete
action-card deletion retains chronological following. Both the button and
Delete/Backspace keys support rapid cleanup.
The Events inspector defaults to **Auto apply**, beside Apply: finished number
or reference edits and selector changes update the undoable working copy, not
the saved file. Turning it off stages changes for explicit Apply. Refresh,
selection and Undo/Redo cannot trigger auto-apply, and unchanged Apply does not
create duplicate undo steps. Changing a point to a non-cue control clears its
obsolete cue/loop reference instead of silently coercing it back to a cue.
Continuous-to-continuous type edits retain the ramp curve; incomplete cue IDs
report a non-modal error without mutating the model.
EQ authoring has a UI-only neutral ceiling: LOW/MID/HIGH pointer edits,
performance sliders and numeric arrow/wheel steps top out at 0.5 (unity gain).
Events → Value still accepts explicit numeric boosts up to 1.0, as do the
numeric Initial State and All fields editors. EQ lanes normally span 0–0.5;
lanes containing an authored boost display 0–1 with a neutral reference line.
Selection, Undo and timing-only drags retain existing boosts. Changing another
control type to EQ caps the proposed value at neutral. Filters, FX, stems,
live mixer controls, playback and serialized ranges are unchanged.
Starting preview reconstructs cursor state by rendering the private graph from
beat zero, then routes only that graph to MASTER. It can resolve the currently
loaded deck assets while the library scan catches up and does not mutate the
application-wide cursor during preparation. A Write Automation take
punch-replaces touched streams as one undo command. Autosave drafts, source
hash conflict detection, forced Save As for legacy/endpoint edits, and
schema-level validation keep library files non-destructive and reopenable.
Live setup and editor audition now share `TransitionPlayback` preparation,
including Tutor's transport-only restrictions. Perform and preview both use
the outgoing anchor and roll that deck; historical outgoing initial position
and playing fields remain preserved, not alternative playback-start controls.
The transport trace follows that same entry rule. `TransitionPlayer` supplies
both paths' cue/loop allocation, grid-adjusted tempo, setup events, held-cue
PLAY latch, interpolation, and compatibility exclusions. Complete starting
value lookups include FX and stems, including legacy partial-state ramps.
Preview inherits role-mapped live trim, key lock and crossfader (which remain
outside the file), without changing the live engine or permanent song cues.
Its ring carries musical timestamps, so the cursor follows consumed audio,
not the producer's buffered future. Cursor reconstruction clips the last
render to a sample instead of overshooting by a whole preview block.

Parity means the same recipe and starting controls: synthetic offline renders
and the actual editor MASTER-ring path are compared at identical clock steps.
It is not a promise of sample-identical live-device output. Live Perform still
dispatches on the GUI timer, preview dispatches at render-block boundaries,
PRIME intentionally retains accepted live outgoing tempo, and an already
playing deck can have FX/stretch history or manual changes absent from a fresh
audition. Audio-clock event scheduling and a defined DSP-history policy remain
necessary for a stronger sample-accurate guarantee.

The editor explicitly labels WHEN (elapsed transition beats) versus WHERE
(canonical song beats), explains value units and ramp destinations, and links
launch gestures to their source cue. A default-on gesture checkbox moves cue
press/PLAY/release together on an inspector timing edit; raw editing remains
available, sort preserves same-beat order/selection, and the group edit is one
undo step. Outgoing setup position/playing/tempo are read-only derived values
in Initial State; Transition details edits their authoritative controls.
Drag snapping defaults Off in both the timeline and its selector; the timeline
is explicitly initialized from the selector before the first interaction.
Precise numeric fields step by 0.01 beat. Optional
controller teaching hints collapse to keep the common inspector compact.
During cue, loop-boundary, label, action or automation drags, a thin cyan
center guide crosses both waveform lanes and the automation area. Its live
readout distinguishes source-song beats from transition time and stays inside
the visible scroll viewport. The guide follows actual snapping/clamping and
the selected loop repetition, not the pointer's off-center grab position.
Discrete action cards now follow the pending drag too. This is paint-only
feedback until release, which remains one undoable edit; no replay/data format
or permanent song-cue changes are involved.
The editor also offers whole-mix keyboard transport: held C auditions from the
cursor and returns on release, Space while held latches that audition, and an
ordinary Space starts or pauses preview. The play-from-cursor button establishes
the same audition cue; STOP and natural preview completion return the playhead
to it, while pause/resume preserves it. These shortcuts work after clicking
buttons or tables, while text and value editors retain normal keyboard input.
Selecting a transition with stem controls or non-unity initial stem levels
shows a setup warning and PREPARE STEMS action for the affected physical decks;
Perform and Prime remain gated until those stems are attached rather than
silently falling back to full-track audio.
PRIME mismatches use a separate amber layer on the main controls: sliders get
an exact target line/handle, dials a radial marker, and discrete states a target
tooltip. Targets are recomputed continuously and disappear individually when
resolved. Tempo-range changes from either the UI or MIDI immediately reproject
the amber marker, including a target previously clipped at the old range limit;
the overlay cache includes displayed fractions as well as authored values.
A failed PRIME keeps useful targets visible until correction,
selection change, or Abort. Outside Tutor, PRIME may restore deck setup (never
crossfader). Tutor PRIME and Tutor Perform prepare only transport positions,
cue positions, loop bounds, and temporary transition cues/loops; hardware-
facing musical controls must be matched physically. Tutor PRIME is strict and
requires a second explicit click after correction, while Tutor Perform treats
setup differences as advisory. During an armed/running Tutorial, a distinct
green layer interpolates authored step/linear/S-curve targets on the main
controls without changing audio or scoring.
Discrete loop failures are action-oriented: an unwanted active loop names the
FLX4 4 BEAT/EXIT button, while a required inactive loop names its allocated
CUSTOM pad when available or gives the exact LOOP IN/OUT beats. Tutor setup
also preserves a currently active loop and its bounds across position
preparation, preventing the preflight itself from silently resolving the
mismatch.
The virtual FLX4 mirrors live controls, pad state, LEDs, and channel meters;
prose/countdown/reset guidance lives in the transition control panel above
CLOSE ENOUGH. Perform gives the guided run up to eight beats of pre-anchor
countdown; Prime arms the same guidance against the live outgoing deck.

### CUSTOM stem-echo actions

NORMAL CUSTOM pads offer Saved loop / custom audio, Vocal Echo and Instrumental
Echo through their right-click Pad action menu. The optional local assignment
action is validated only for CUSTOM; older settings retain saved-loop/audio
behavior. Switching actions preserves track cues, saved loops and assigned audio
paths. TRANSITION CUSTOM remains protected. Wet level and beat length are
configurable, defaulting to 50% and half a beat.

Stem echo is momentary: Vocal Echo enables vocals and mutes melody/bass/drums;
Instrumental Echo does the inverse. Press sends those four stem levels plus
echo type, wet, beat length and enable through ControlBus. Release restores
the previous FX settings and all four fractional stem levels. Switching modes,
banks or overlapping FX pads also releases the held action. Reloading a track
discards the old snapshot so a late release cannot overwrite the new deck's
state. Without attached stems, the pad explains preparation and changes nothing.

Clicking a populated NORMAL or TRANSITION CUSTOM loop pad while playing past
its Loop OUT explicitly jumps to the exact saved Loop IN and continues looping.
The UI emits the existing Stop / loop press / Play gesture through ControlBus,
matching the editor's explicit loop-launch sequence; capture/replay therefore
retains the jump without changing the meaning of old saved-loop arm events.
Before or inside the loop, presses still arm without seeking. Stopped pads
retain hold-to-preview / PLAY-latch behavior, and release after a playing jump
does not stop transport. Permanent loop/cue metadata is unchanged.

Every press/restoration action carries its pad input hint. The recorder retains
these as discrete steps, including quick taps, and thins subsequent manual knob
movements separately. Replay uses ordinary FX/stem controls, not a local pad
assignment. No transition schema, control ID or capability change is needed.

### Tone-play authoring and shared sampler

The editor's Tone play workspace separates a canonical outgoing-song source
slice ruler from a transition-beat piano roll. Drag IN/OUT or type exact source
beats; draw, move, resize, delete or duplicate notes and edit pitch/start/gate/
velocity. The same document undo stack and guarded Save/Save As path own edits.
Source navigation has independent −/+ zoom buttons, Fit slice, Whole song,
pointer-anchored Command-wheel zoom, wheel panning and a horizontal scrollbar.
Opening a stored slice or enabling a new instrument fits the source selection;
navigation never changes its stored bounds. START/END handles remain separate
even at overview scale; fractional grid labels and PCM detail support close
trimming. The source header shows seconds and beats; Preview slice auditions
the source at its original pitch, distinct from Preview mix.

The piano roll supports ruler-drag bar ranges (using the outgoing meter),
rectangle selection and Shift-click membership. Copy/Paste (Command-C/V) keeps
relative timing, pitch, gates, velocity, unknown note fields and a selected
range's leading/trailing silence. Paste begins at the cyan cursor and advances
it by the copied range for repeated phrases. Duplicate, move, resize and Delete
operate on the selected group; each edit is one undo command. Clipboard payloads
are size-bounded and validated before mutation, and never replace source slice
or instrument settings. Snap exposes 1, 1/2 … 1/64 beat and Off; drawing uses that
length instead of imposing a quarter-beat gate. Piano zoom now reaches 1024 px
per beat so a 1/64-beat note has a usable resize edge. Minimum note duration
remains the existing 1/64 beat; no format or playback semantic change is needed.
Piano keys audition one isolated pitched note through the exclusive MASTER
lease; returning restores the prior editing cue and cannot write an automation
take. Preview mix/C/Space reuse normal editor audition. No automatic migration,
source-audio writing, beatgrid edit or permanent cue change is involved.

`TonePlayPattern`/`TonePlayNote` are optional typed transition data, with safe
range/polyphony validation and unknown-field retention. `tone-play.v1` gates
compatibility. Source slices use canonical track coordinates even while editing
a legacy recipe; the recipe's transition anchor keeps its normal format-aware
conversion. Enabled tone patterns refuse Tutorial in both UI and player, with
an explanation on the disabled Tutor button. Legacy `.gvt` writes reject tone
data before opening the target; modern editor saves remain separate YAML files.

Optional `source_stem: vocals` (`tone-play-stem-source.v1`) selects the prepared
outgoing vocal stem for sampler notes and ordinary holds. Preparation copies
only the bounded slice to immutable float PCM; missing/incomplete stems fail
closed. The default/full-mix path and old recipe sound are unchanged. The editor
exposes Vocals only; isolated slice/key and whole-mix previews use the same
source. The navigational waveform still shows the source song's full mix and
the tooltip makes that distinction explicit. Stem preflight/export/phone
requirements include this mode independently of mixer stem actions.

`AudioEngine::prepareTonePlay/clearTonePlay/tonePlayBeat` manage a GUI-prepared
immutable PCM slice and schedule. `TransitionPlayer` prepares it at arm and
uses the appended, runtime-only `TonePlayEnable` ControlBus action to enable or
stop it. That action is excluded from recording, timeline parsing and editable
lanes. `TonePlayProcessor` owns a fixed 16-voice array and the scratch path's
band-limited resampler, initialized off the callback. A seq_cst reader gate
drains callbacks before replacing/freeing source data; the audio thread never
allocates or waits on a lock. Notes are sample-clocked from the outgoing entry
crossing; subsequent loops, seeks and stops do not retrigger the melody. The
clock integrates outgoing tempo, and live automation reads that same published
beat. Ordinary non-tone transition scheduling remains unchanged.

Sample voices join the outgoing deck's post-fader master and PFL streams, with
their own gain, before crossfade and limiting. They layer by default; optional
replacement ducks only original outgoing audio across the authored note phrase.
They intentionally do not inherit the song's EQ/FX/stem/fader processing. A
classic one-shot pitch shift also changes slice playback length; gates only
shorten it. Preview, Perform and set export share this engine path, and the WAV
manifest embeds the same YAML pattern. Tests protect fractional onset, octave
pitch, block-size invariance, loop/stop clock continuity, safe replacement,
both physical deck mappings, real editor-ring parity and exported audio/data.

The optional `TonePlaySustain` adds one independent background vowel beneath
the foreground notes, gated by `tone-play-sustain.v1`. Its canonical loop IN/OUT
stay inside the original slice; transition start/length, pitch, gain and fade
times are independent of the piano-roll events. Preparation crossfades one
periodic cycle in immutable memory. The audio thread uses a dedicated single
voice with periodic band-limited reads and sample-clock attack/release, never
retriggering notes or changing deck loops. Both layers share the outgoing
sampler clock and route. No allocation, locking or unbounded growth occurs in
the callback. End/replace-outgoing calculations include enabled holds.

The editor's BACKGROUND HOLD panel exposes these parameters, a purple vowel
selection mode inside the amber source slice, and isolated Preview hold through
the same MASTER lease. Preview slice/piano keys explicitly exclude the hold.
A purple dashed band behind the green foreground notes shows the held interval.
All hold edits use document validation/Undo; trimming the source so it excludes
the hold is refused, not silently remapped. All-fields/YAML sees the same model.
The background region and crossfade are authored, not automatic pitch detection;
auditioning a steady vowel remains necessary for a natural result.

Optional `TonePlayPitchGlide` (`tone-play-glide.v1`) gives the hold a target
sampler key, motion duration and optional initial delay. The shared DSP changes resampling rate
continuously in semitone space while preserving phase, and holds the target
after arrival. No foreground gate/pitch, deck control or source grid changes.
Absent glides keep the previous constant-rate path. BACKGROUND HOLD exposes
Glide pitch / To note / Over beats / Wait before; the piano roll draws flat,
rising/falling, then flat guide segments. Positive delays additionally require
`tone-play-glide-delay.v1` and preserve phase through both pitch boundaries.
Optional smooth easing (`tone-play-glide-curve.v1`) applies smoothstep in
semitone space and draws the same curve in the piano roll. Hold target adjusts
the total hold length explicitly. Isolated Preview hold plays the full authored
hold, including its filter sweep, with filter coordinates translated to the
hold's start rather than truncating the target hold.
Validation, unknown-field retention, Undo and the same
capability guard apply in desktop preview/Perform, export and the phone runtime.

Optional `TonePlayFilter` (`tone-play-filter.v1`) inserts a stereo two-pole
Butterworth high-pass/low-pass after the sampler's notes, held voice and effect
returns. Cutoff follows a logarithmic transition-beat sweep, then stays at its
target. Bypass is exact before the authored start, followed by a 240-sample wet
ramp. Biquad coefficients update every 16 samples, independent of render block
size; filter state is warmed before entry and reset on prepare. Preparation
copies parameters off the audio callback; rendering allocates nothing and
touches no deck filter state. Disabled/absent filters retain the old path.

Optional `TonePlayEffects` (`tone-play-effects.v1`) sends only foreground notes
to independent echo/reverb returns using DeckFx, leaving the direct sample
unchanged. Return storage/type selection and wet-only initialization happen in
prepare, off the audio callback. Returns use the sampler's effective tempo and
continue after gates until the bounded, faded tail end. The background hold
never feeds either effect; optional smoothed foreground ducking lowers only
that hold to reduce masking of short pitched notes. All instances remain local
to the sampler and reset on prepare/clear. No shared deck FX state is modified.
Editor slice/key audition includes the full tail; hold-only audition has no
foreground sends. Perform, preview and offline export use the same path.

Optional `TonePlaySustain::continueVocalFromBeat` (`tone-play-vocal-continuation.v1`)
continues the vocal from an explicit canonical source frame before its first
loop wrap. Preparation copies only the required vocal-stem slice via the GUI-only
`Deck::preparedStems()` snapshot; missing/incomplete stems fail closed. A raw
forward intro reaches the loop's crossfaded tail, then joins the periodic cycle
without resetting phase. The initial sampler key must equal root (native pitch).
The intro and periodic buffers are immutable, bounded by the existing slice
limit; callback reads/late-entry phase integration allocate nothing. Short hits
still use their selected full-mix/vocal source. This is phase-continuous vowel looping,
not a claim of automatic pitch detection or a general time-stretch algorithm.

The BACKGROUND HOLD panel exposes Continue live vowel / From song beat and locks
Start note to root while active. Authors align the explicit source beat with the
song heard at handoff (including any earlier transport changes), and fade the
original vocal down as the hold fades up. Isolated hold audition retains the
source coordinate while relocating only its transition onset. Desktop preflight,
editor, set rendering and phone packaging all require outgoing stems for this
mode even when there are no stem events. Existing holds remain byte-compatible
and use their prior full-mix looping path.

## Offline set recording

### Portrait transition video

Library → Transitions → right-click → **Export portrait video…** opens a
separate, cancellable export dialog. `--export-video RECIPE` opens that dialog
without the main app; `--render-transition-video RECIPE --output NEW.mp4`
is its headless equivalent. Optional `--width`, `--lead-in`, `--tail`,
`--no-key-lock`, `--show-mixer`, and explicit outgoing/incoming audio paths
select export presentation/context only. A single recipe and its saved grids,
cues, loops and automation are never rewritten. Missing stems, incompatible or
ambiguous assets, unsupported capabilities, changed source data and known
catalog/cache grid disagreements fail closed.

The `gvtvideo` target owns the Qt vector portrait painter and export dialog;
it is not part of the mobile runtime. Its dedicated worker creates a private
ControlBus/AudioEngine/TransitionPlayer using shared Perform setup and external
sample-clock scheduling. Blocks split at recorded events and video boundaries.
Actual deck positions and musical control values are sampled at each video
frame; loop wraps, stopped decks, EQ, faders, stems and FX therefore describe
the audio actually rendered, not an independently interpreted timeline or GUI
timer. Source waveforms use the normal decoder's low/mid/high bands. Human
launch gestures fold as in Event Sequence; movement captions retain individual
ramp intervals and omit constant-value segments. The controller drawing shares
physical target geometry with `Flx4TutorialWidget` via `Flx4SurfaceLayout.h` and
uses the tutor's value-sensitive hardware mappings. Physical controls glow and
count down from eight beats before each action, then show NOW for the press or
ramp duration. Recorded pad-mode gestures retain their pad target; unsupported
actions stay explicitly labelled APP in the action sequence. Tone-play notes
use a falling-note piano with active keys rather than a fictitious FLX4 target.

Exports default to 1080×1920, 30 fps, eight beats before entry and eight beats
after completion, with key lock enabled. An active initial outgoing loop omits
linear pre-roll; audio-start bounds shorten it. Tail continues the authored
ending state, without inventing a mix/reset. Ending is rounded up by less than
one video frame. Presentation fills the portrait with equal 32-pixel side
margins at 1080p. Song headings sit directly above stacked waveforms; the FLX4
board remains visible below them, followed by a large current-action cue and
the action sequence. Tone-play clips also include the piano below the board.
The sequence prioritizes active moves, then upcoming steps, and retains the
last completed steps after the handoff. Pre-roll and piano idle states show
preparation/completion captions. The composition scales uniformly at all
export sizes; it no longer shifts left to reserve platform-specific overlay
space. No CoreAudio device, live deck or editor MASTER lease is touched.

FFmpeg receives raw RGB frames and a temporary PCM WAV, producing H.264/yuv420p
with AAC audio and fast-start MP4. Bounded pipe waits/cancellation and a private
temporary directory prevent partial outputs; a final no-overwrite rename
commits only a completed export. Existing destinations are refused. FFmpeg is
an external prerequisite, not downloaded or installed automatically. The clip
is bounded to ten minutes and one transition. No upload/publication or source
audio tagging occurs. Video export does not modify BPM to conceal authored
drift: playback context and saved transition semantics remain authoritative.

`SetRenderWindow` owns an ordered, read-only snapshot of transition recipes and
metadata-only asset profiles. Its QtConcurrent worker constructs its own
ControlBus, AudioEngine and TransitionPlayer in the worker thread. Progress is
queued back to the GUI; cancellation/destruction joins the worker safely.
Only two assets and their needed stems are decoded at once. `readSetCatalog`
reads catalog identities/bindings and prefers the effective saved cache BPM
and beat-zero anchor when the cache path and nonempty asset SHA-256 match the
catalog and both grid values are valid. Beat-editor saves update that cache
before a later library load refreshes the catalog; CLI exports must not reuse
the old catalog grid during that interval. Detector-only analysis fields are
never substituted, and canonical arrangement offsets remain catalog-owned.
Missing, unverified or malformed cache grids retain the catalog profile.
These metadata reads never decode audio, re-analyze or persist user setup. Asset SHA-256 and
decoded fingerprints must still match; changed/deleted queued recipes require
an explicit reopen/re-add. No source transition, permanent cue or audio tag is
written. Explicit stem preparation uses the existing cache workflow.

Play-order rows display the authored transition name, with endpoint song titles
in the tooltip (song-pair fallback only for unnamed legacy entries). The library
puts the Transition column first. Long table labels elide in the middle so named
attempt/version suffixes remain visible; full names remain available on hover.

`SetRenderer` resolves chained endpoints to shared assets and disconnected
outgoing endpoints to extra assets. The plan exposes outgoing/incoming track
indices, missing stem indices and restart boundaries. It rejects missing or
ambiguous choices, unavailable stems, unsupported recipes and stopped/looping
incoming handoffs. Disconnected or passed entries use a restart boundary. The shared
transport trace predicts these checks. Rendering uses the same setup, Perform
positioning, semantic cue/loop resolution and external-clock TransitionPlayer
as editor preview, not a second control scheduler. Rendering clips blocks at
event boundaries, scheduling discrete launches to within one sample. Existing
live replay remains GUI-timer driven; this does not eliminate that jitter.

The first song starts at file time zero at the first transition's BPM. Each
subsequent solo section integrates a linear-in-time BPM ramp from the actual
incoming exit tempo to the next recipe's master BPM. Its duration for B source
beats and endpoint tempi P,Q is `120*B/(P+Q)` seconds. Automation inside a
transition is unchanged. The same solo interval linearly interpolates the
actual LOW/MID/HIGH knob positions to the next outgoing setup in normalized
knob space (not linear amplitude). All three reach their exact target before
the next setup is applied, preventing the old instantaneous EQ reset. First
song EQ starts at the fresh deck's neutral state; the final tail retains its
ending EQ. A missing captured target retains the live value. An audible
handoff with no renderable solo interval and differing BPM/EQ uses a restart
boundary. Faders, filter, FX and stems are not part of this EQ bridge.
The outgoing deck is retired at its authored end
(legacy end fallback: last executable event + one beat); the incoming state
continues until the next entry. The last song plays to file end. There is no
modification of authored moves. At a restart boundary, the current song plays
to its end with a three-second output fade, reaches silence, then the next
outgoing song starts at file time zero with a three-second output fade-in.
The two fades never overlap, and work identically in export and live streaming.
Key lock is a set option (default on); trim defaults to unity and manual
crossfader to center. Crossfader data in recipes remains inert.

`RecordingWav` is a synchronous private disk sink using QSaveFile, distinct from
the live MasterRecorder ring. It never drops ring-buffer blocks or commits a
partial/cancelled recording, refuses an existing output, and enforces RIFF's
4 GiB limit. PCM encoding matches REC MASTER: 48 kHz, stereo, signed 16-bit.
The appended `gvtm` chunk contains UTF-8 JSON `gravitino.recording` version 1:
title/date, output format and frame count, track identities/grids, every
transition's full portable YAML and exact start/end frames, key-lock setting,
solo tempo ramps, and handoff policy. Renderer `offline-set.v2` additionally
records `eq_ramps` with song_index, start/end_frame, linear-time curve,
normalized-knob domain and LOW/MID/HIGH from_values/to_values. These derived
bridges do not alter any embedded recipe or the transition schema. INFO
title/software/date/comment tags and
`cue `/`LIST adtl` chapter markers are independently readable by standard WAV
players. `readRecordingManifest` is a bounded, read-only chunk reader. Recipes
are data, never commands. Live REC MASTER manifest capture and importing these
embedded recipes into the transition library remain separate future work.

Local `.set.json` queue files are `gravitino.set` version 1 with title, key_lock,
ordered transition_paths and optional explicit asset_paths. They contain local
paths and are not portable replacement transition documents. Both .gvt and
.transition load through the format-neutral reader. Song-list autoselection
uses portable files only, avoiding duplicate legacy migrations.

## Live queue decks and preparation

`LiveSetSession` owns a separate GUI-thread ControlBus, AudioEngine and
TransitionPlayer. Its audio source renders those live decks directly, so the
visible mixer/transport controls affect the program immediately. A dedicated
one-thread pool verifies and decodes the next audio/stems without competing with
library analysis. Revision tokens discard stale loads after queue edits, stops,
or manual takeover. Source grids, recipes and permanent cues are not rewritten.

The automatic coordinator uses the existing transition setup/player and shared
set planning/BPM/EQ functions. A precise GUI timer dispatches automation; an
atomic audio-frame clock advances transition time, including authored silent
sections. The outgoing song stops at the next entry while a late decode finishes.
Two live decks are retained, plus the bounded pending decode. There is no
prerendered 30-second program buffer. Offline set export retains its shared
sample-boundary streaming renderer; its PCM parity tests do not assert that GUI
automation has sample-exact timing.

A separated fade join is consumed once its replacement outgoing song finishes
loading. The coordinator then enters Solo and arms that song's forward-crossing
trigger; the original whole-set plan must not leave it in FadeTail. Replanning
later entries preserves this consumed state for an unchanged current entry,
while current asset/position checks can still require a new fade join.
The live session retains performed fade boundaries separately from pending
restart instructions. The planner merges those live decisions with its static
red lines, so a late queue addition or changed playback position cannot silently
select an unmarked fallback. Completed fade markers survive later queue edits.

MainWindow has two persistent deck/mixer/waveform workspaces. Selecting
**Preparation decks** or **Live queue decks** changes the visible library,
control targets, performance pads, pickup indicators and controller LEDs.
The pinned `MidiEngine::setControlTarget(ControlBus*, AudioEngine*)` contract
selects an existing, longer-lived graph and rearms absolute-control pickup.
Both graphs retain track positions, mixer values and transport when switching.
Manual live musical controls cancel current automation but retain the planned
entry when its songs still match. A lock-free audio-render crossing latch fires
only when forward playback reaches the entry, not because a GUI poll sees a
position beyond it. Rewinding before it permits another crossing, including a
retry after interrupting an active transition. A late decode holds at a latched
entry; seeking elsewhere clears that latch. Loading a different live song
cancels the pending trigger. The set can also restart at any selected song or
transition. Paused mixing adjustments preserve pause. The status shows the
actual live song(s), while the live waveform header shows entry beat/countdown
or transition progress. Both live waveforms use the preparation panel's shared
human-action/cue projection and update on entry/track/queue changes, not every
audio or UI tick.

`AudioEngine::acquireLiveProgram` replaces MASTER with the live graph while the
original graph feeds the preparation output. A headphone connection is optional:
`switchPreparationOutput` selects a named stereo device, automatic FLX4 PHONES
3/4 (empty preference; otherwise muted), muted (`__muted__`), or explicitly
shared main output (`__master__`, which follows main-device changes). Selecting
the same named device as the current main output also enables sharing.
`preparationSharesMaster()` reports that routing choice. Shared mode sums live
and preparation/editor audio in the single primary callback, with bounded
samples, no second device stream and no doubled preparation signal when live
routing is absent. The logical live-program recording tap stays before this
physical-output sum, preserving recordings without audition audio. Settings,
the queue selector and status banner warn that both workspaces are audible;
pause the live queue to audition preparation by itself. Editor status names
the actual route instead of always claiming headphones. The preparation test
tone follows the selected route, including shared main, but stays out of the
recording tap. Settings and Live Queue persist this preference; losing a
separate preparation device never implicitly redirects it to MASTER.
The selected preparation output receives the full, post-fader preparation mix
whenever neither channel headphone CUE is selected, **independently of whether
Live Queue has acquired MASTER**. Channel CUE still overrides this with the
existing pre-fader CUE/master monitor mix. Editor preview likewise feeds the
preparation route with or without live routing; the secondary device consumes
the same bounded ring and never advances either deck a second time. With no
live program, ordinary MASTER playback/recording and MASTER editor audition
remain available as before; selecting a preparation output does not mute MASTER.
Muted/unavailable preparation never changes that MASTER ownership, and the
existing explicit-return guard still prevents prep leaking into a live program.
Audio source lifetime gates drain readers before detach/destruction;
the callback introduces no locks or allocations. Pause, stop, EOF and errors
retain routing until explicit return; return requires stopped preparation and
no editor preview. Shutdown drains the output before destroying the live graph.

The planner adds transitions by double-click or drag and reorders with an
internal mouse drag/insertion line. Selecting X→Y ranks Y→*, *→X, X→*, *→Y,
then unrelated entries, with alphabetical order inside each group. Overlapping
matches appear once in their earliest group; the focused row anchors suggestions.
Suggestion matching compares all recording-identity aliases, so an older
gvfp1-only endpoint still matches a newer endpoint carrying that same gvfp1
plus a structural fingerprint. Titles alone do not join conflicting identities.
After a successful addition the old search is cleared and suggestions scroll
to the top; explicit searches remain active while browsing existing queue rows.
Upcoming entries can be replaced, removed or reordered while playing, with
validation before committing to the live session. Only completed/in-flight
transitions are protected during automatic playback. Starting at a later song
checks its remaining suffix, so earlier missing stems do not block it.
Shift/Cmd/Ctrl selection supports ordered group dragging, removal and clipboard
cut/copy/paste. Paste inserts after the last selected row (or appends with no
selection), respecting the live prefix and 200-entry limit. Clipboard recipes
are immutable window-local snapshots identified by a custom system-clipboard
token; rejected cuts preserve both the prior clipboard and queue. Shortcuts
belong to the queue, leaving normal text-field editing intact.
The independent **Search live queue** field filters by authored transition name
or either song title, case-insensitively, and shows matching/total counts.
Filtering only hides rows; the full request, export and live play order stay
intact. Hidden selections are cleared and excluded from cut/copy/remove/drag;
all visible actions retain their original queue indices. Filtering survives
queue refreshes and edits. Play selected falls back to the first visible row;
with no matches it reports that and does not interrupt an already-running set.
Red repeated-song text and row labels count separate song occurrences, joining
the incoming/outgoing sides of a normal handoff. Restart joins count another
play. Recording-identity aliases are grouped transitively; title collisions
alone do not count. Warnings are advisory and never block intentional repeats.
Right-click offers either song endpoint, direct transition start, or replacement
with the selected available transition. The main workspace owns pause, stop
and manual takeover; closing the planner leaves playback running.

Disconnected, passed or incompatible joins play the previous song to its end
with a three-second fade-out, then fade the next outgoing song in from its
beginning without overlap. Faint red row boundaries mark these joins. Missing
stems highlight song names and reveal Prepare missing stems. Queue edits never
rewrite saved transitions. The current entry is emphasized during playback.

Headless checks cover source isolation, pause/EOF, independent live/preparation
states, manual takeover/resume, later starts with missing earlier stems,
upcoming replacement, actual row dragging and Y→* suggestions. Export tests
continue to compare stream samples and exported PCM within WAV quantization.
Physical FLX4 routing/LEDs and sustained gig load still need hardware audition.

## Saved branching Set Planner

`SetPlan` is a local DAG of canonical song nodes and immutable recipe references.
The graph is distinct from the force-directed library explorer and from the
linear `.set.json` queue. Each non-leaf node names one default outgoing edge;
the selected start and defaults produce one ordered route. Optional labels,
layout and compatible local audio preferences belong to the graph, never the
source transitions. `.setplan.json` uses `gravitino.set-plan`, version 1, atomic
`QSaveFile` writes and bounded parsing (2 MiB, 256 nodes, 1024 edges; a playable
route contains 1–200 transitions). Validation rejects cycles in all components,
including off-route branches. Edits are transactional. IDs and known recording
aliases join nodes; a conflicting identity is not merged merely by song title.
Recipe resolution prefers exact path + ID, then a unique ID after rename, and
rechecks endpoint identity. Missing or ambiguous recipes block the affected
route rather than silently selecting a replacement.

`SetPlanLive` adapts the chosen path into the existing `SetRenderRequest` and
`LiveSetSession`. It owns no audio device, transport timer or alternative replay
implementation. Preflight resolves/pins the chosen audio and rejects joins that
the ordinary linear queue would handle with a fade/restart. Active/completed
edges and the start song are immutable while attached. Upcoming route edits
delegate to `updateUpcoming`; a branch whose entry has already passed is refused
before changing the schedule. This also allows extending the final playing song.
`LiveSetSession::scheduleRevision()` identifies accepted schedule changes,
separate from decoder cancellation generations. Editing through the ordinary
queue or manual takeover detaches the graph, preventing competing planners from
silently replacing one another's playback. Restarting a graph requires stopping
the existing session explicitly. Source snapshots remain validated against disk.

An explicit **Play from here** / **Fade in from here** uses a session-local start
node and preserves the graph's saved start. Preflight resolves only that default
suffix, so earlier songs are not required. A leaf becomes one explicit local
asset with no transition; `planLiveSet` validates that one-song request while
the export planner keeps its transition requirement. A leaf can gain a future
outgoing edge through the same seamless live-update checks.
**Play silently from here** uses the same route with a silent-start flag. Both
live channel faders close through ControlBus before loading; the starting song
plays at fader zero and the UI opens the live workspace. A GUI-thread hold
suppresses scheduler automation and atomic entry arming until a human UI/MIDI
event opens the outgoing fader. Seeking/manual takeover retains this hold;
unmuting re-arms only a fresh forward entry crossing. The hold stops at EOF
instead of advancing silently into another song. Ordinary and fade-in starts
reset it, including starts queued behind a canceled decode. PFL stays pre-fader.
LiveSetSession applies optional output fade-in and explicit fade-to-stop gains
in its existing audio callback using atomic frame counters (no allocation or
locks). Tick completes the stop after silence; it does not advance the queue
to another edge during fade-out. Musical replans wait until that stop, while
ordinary label/layout changes remain independent. Authored faders, recipes,
preparation audio and recording formats are unchanged.

`SetPlannerWindow` provides stable-ID selection, draggable nodes, default-path
highlighting, edge labels, per-song audio choices and live/preparation controls.
Label/layout and off-route-only edits bypass live replan; item drag callbacks
update paths/positions but never clear/rebuild their scene. Scroll bounds stay
fixed while a scene item owns the mouse grab; a coalesced timer updates them
after release, avoiding Qt's synchronous scroll-range/mouse-move recursion.
Canvas destruction disconnects scene callbacks before its member data is freed.
A presentation timer
reads existing live state only. Library/stem changes debounce preflight and add
new recipes to the browser; adding one to the graph is explicit. File relocation
is guarded during live/visible planning; hidden plans follow audio path changes
in memory and become dirty, without rewriting saved plans automatically.
The main preparation/live workspaces, MASTER lease, selected headphone output,
MIDI isolation and existing controller LEDs remain authoritative. Closing a
planner prompts for unsaved graph work but does not stop live music. Export
flattens the default path into the existing linear queue/renderer.

Tests cover bounded persistence, aliases, cyclic/repeated-edge rejection,
default selection, missing/renamed sources, actual mouse drags, node/label edits
without audio reloading, live branch replacement, active-prefix protection,
passed-entry refusal, final-song extension and competing-queue detachment.
Physical FLX4/headphone routing and long gig loads still require hardware checks.

## Local app control

The GUI enables a same-user Unix socket after constructing MainWindow.
`src/ipc/LocalServer` handles bounded newline-delimited JSON-RPC requests;
`src/ui/AppControl` adapts them to the existing planner, LiveSetSession and
ControlBus. All dispatch/serialization runs on the GUI thread. There is no
network listener or audio-callback IPC work. MainWindow owns and destroys the
control server before its playback/UI children.

AppControl retains 1,000 timestamped diagnostic events. LiveSetSession emits
decision events on its GUI coordinator: entry crossing, decode state, transition
start/end, fade reasons and takeover. Diagnostics read existing transport
atomics and include both workspace states and planner validation/markers.
The API exposes saved recipes and grids read-only; musical controls go through
the appropriate bus with normal UI takeover behavior. Queue changes preserve
the live prefix and export guards. See [IPC.md](IPC.md) for commands, protocol,
limits and `tools/gravitinoctl.py` usage.

## Testing

- `ctest` unit tests in `tests/` (portable/legacy round trips and hostile YAML,
  multi-format identity, catalog/cue behavior, BPM, EQ, scheduler timing).
- `./build/gravitino --selftest`: headless offline render — loads two demo tracks,
  migrates a scripted legacy transition through portable YAML, replays it via
  the *real* engine (offline mode), and writes `selftest_out.wav` plus beat/RMS stats. This is how agents verify
  audio behavior without ears.
- Test MP3s on this machine: `~/Music/PioneerDJ/Demo Tracks/Demo Track 1.mp3`
  and `Demo Track 2.mp3` (both ~130 BPM electronic, ideal).

## DDJ-FLX4 notes

Appears as MIDI device "DDJ-FLX4". Mapping constants in
`src/midi/Flx4Mapping.h` (derived from the public MIDI spec / Mixxx mapping).
Channels: deck1 = ch0, deck2 = ch1, mixer = ch6. Jog: CC with relative ticks;
platter touch = note. LEDs: send the same note/CC back with velocity 0/127.
The two five-segment channel meters use the documented `B0/B1 02` output and
receive dB-scaled post-EQ/filter/FX, pre-fader peaks every 40 ms.
Hot-plug: MidiEngine polls port list every 2 s; connect/disconnect anytime.
Controller disconnect clears any pending soft-takeover gate. Tutorial mode
does not arm post-replay takeover. Manual FREEZE HW remains selected across a
disconnect/reconnect, with all physical values returning to unknown until the
controller reports them again. Tutorial's virtual FLX4 diagram still mirrors
and scores gestures, while the main controls carry the independent green live
target layer. Recorded performance-pad `via=` hints illuminate the actual
pad layer and pad number, while transition-critical hot-cue mappings are
checked before a cue can be deleted.

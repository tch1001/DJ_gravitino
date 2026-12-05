# STATUS — agent handoff board

> Keep this file current. When you finish or abandon work, update your section.
> An agent with zero prior context must be able to resume from this file plus
> docs/ARCHITECTURE.md and docs/TRANSITION_FORMAT.md.

## Current state (update the date/line when you change things)

### 2026-12-05 — Checkpoint commit of the 2026-10-16 to 2026-10-23 work

At the user's request, committed everything described in the entries below
from 2026-10-16 (keyboard transport/pads, search focus) through 2026-10-23
(Set Planner, node-drag crash fix, selected-node starts/fades, silent start).
The "no commit" notes in those entries are superseded by this checkpoint.
The build and tests were NOT rerun for this commit; the last recorded full
pass is the 2026-10-23 entry (55 serial CTests plus selftest). `git diff
--check` was clean. Not pushed. No user music, recipe, grid, cue or loop was
touched. Whether the `~/Music/Music` startup stall noted on 2026-10-23 still
occurs was not rechecked.

### 2026-10-23 — Silent selected-node start

Added Play silently from here beside the graph's selected-song playback
buttons. It starts that suffix/leaf with both live channel faders at zero and
opens Live queue decks for seeking and manual fader control. Silent-start
scheduler hold survives seeking/manual takeover, prevents an authored entry
from opening the incoming channel, and releases on outgoing fader >0 from
UI/MIDI. A passed entry never fires on unmute; a fresh rewind/crossing retains
the existing manual behavior. Headphone CUE is independent. EOF stops the
silent route; normal/fade starts and stop reset the flag. Pending decoder
restarts preserve the selected mode. No callback allocation/lock was added.

Regression coverage added for actual graph button/switch-workspace signal,
saved-start/dirty preservation, silence past an entry and while seeking,
manual unmute, fresh entry crossing, leaf and canceled-decode starts.
Full build, all 55 serial CTests (68.43 s), isolated audio selftest and diff
whitespace checks pass. Native UI restart verification is blocked by a separate
filesystem stall: launched PIDs 55457/55626 wait in TrackLibrary::refreshFolders
at opendir; a direct `ls -la /Users/fish/Music/Music` and recursive `rg --files`
also hang. Stopped those new startup/diagnostic processes; no active playback
was interrupted. The tested binary is built, but the app is not running.
Sample: /tmp/gravitino-silent-start-launch.sample.txt. No folder was changed
to bypass this problem. Before restarting, saved the user's one unsaved node
position through the existing Save button; the 50-node/49-edge graph differs
only in that node's x/y. Previous graph copy:
tmp/baby-to-i-love-it-before-silent-start-20261023-182310.setplan.json.
No user music, recipes, grids, cues or loops edited. No commit/push performed.

### 2026-10-23 — Selected-node starts, output fades and live hardware controls

The graph's song inspector now offers Play from here, Fade in from here and
Fade out, with a shared 0.1–30 second duration (default 3). Selected starts
follow that node's default suffix and preserve the saved start/dirty state;
active highlights and seamless branch edits use the session-local start. Final
or isolated songs play through one explicit compatible local asset, and can
gain an outgoing transition while playing. Earlier songs are not preflighted
for a selected suffix. Saved graph/linear formats and recipe data are unchanged.

LiveSetSession's existing callback applies the output envelopes using atomic
frame counts. Fade out keeps the current audio until silence, then stops via
the GUI tick; it never auto-advances the queue mid-fade. Paused/loading routes
can stop immediately. Musical route updates are refused during fade-out;
labels/layout remain independent. Manual takeover cancels these envelopes.

Both preparation and live-queue mixers now show hardware-state strips. SHOW HW
defaults to true on each launch. Show/freeze state is synchronized across the
two surfaces; refresh, disconnect and Tutor freeze guards are shared. Hardware
overlays still target the visible workspace's controls and its MIDI target.

Tests cover real selected-node buttons, middle/leaf starts, unchanged saved
start/dirty state, selected-suffix branches, extending a playing leaf, exact
sample gains for fade-in/out, fade-out during transition automation, refusal
of mid-fade route edits, paused stopping and both hardware strips. The full
build, all 55 serial CTests, isolated audio selftest and diff whitespace check
pass. Launched the updated app as PID 52196; native UI inspection confirmed
SHOW HW enabled in both workspaces, the new playback/fade controls and the
loaded 50-song Baby to I Love It graph. Playback was left stopped. No user audio,
transition, grid, permanent cue or loop was edited; pre-existing work remains
uncommitted. No commit or push requested/performed.

### 2026-10-23 — Set Planner node-drag crash

The native crash report showed 4,372 recursive scroll/drag frames: updating
`QGraphicsScene::setSceneRect` from `PlanNode::itemChange` changed scrollbar
ranges, which synchronously delivered another mouse move. `SetPlanCanvas` now
updates edge geometry immediately but coalesces scroll-bounds updates through
a timer. Bounds remain fixed while an item owns the mouse grab and update only
after release returns to the event loop. No scene rebuild or audio replan occurs
on drag. Scene callbacks are also disconnected in the canvas destructor before
its callback/map members are destroyed; closing a selected graph otherwise
corrupted heap memory during child-scene teardown.

The regression uses disposable fixtures, nonzero scroll ranges on both axes,
inward/outward boundary drags, event-loop work while grabbed, position/drop
stability and saved-plan roundtrips. A bounded scene-event filter demonstrated
the old recursive delivery without overflowing the runner's stack. The existing
live-drag check still verifies unchanged scene items and schedule revision.

Full desktop/test build, all 55 serial CTests (including native accessibility),
isolated audio selftest and diff whitespace checks pass. The rebuilt app was
relaunched as PID 49180. Native UI inspection confirmed Baby to I Love It loaded
with 50 songs, about 126 minutes and no branch songs; the user had already
started playback, which was left running. The graph and linear-set files retain
their original SHA-256 values. No source
transition, audio, beat grid, cue or loop was edited. Existing uncommitted work
was preserved; no commit or push requested/performed.

### 2026-10-19 — Saved branching Set Planner

Added **Set planner…** next to Live queue / Record set in both libraries, plus
the Transitions menu. The separate window builds a song/transition DAG from
saved recipes, supports draggable nodes, optional edge labels, one default edge
per song, start-song/audio selection, auto-arrange/zoom and atomic `.setplan.json`
save/open. Linear `.set.json` files can be imported if acyclic; the default route
can be sent back to the existing queue for WAV export. Cycles, missing references,
ambiguous identities and invalid graph fields are rejected without partial edits.

The default route runs through the existing LiveSetSession, MASTER lease and
preparation output, not a second audio scheduler. Future defaults/new edges can
change while playing, including extending the final song. Current/completed
edges and playing assets remain locked. Passed or incompatible entries are
refused instead of silently fading/restarting; the seamless policy is checked
again at the session commit boundary after file validation. The ordinary linear
queue retains its existing fade/restart behavior. Labels/layout never reload
audio. A schedule revision detaches the graph if another planning surface
changes the live queue or the DJ manually takes over. Closing the window leaves
music running; IPC quit refuses unsaved graph edits.

New tests use disposable synthetic audio/recipes for cycle/default/persistence
checks, actual node drags, branch changes, active-prefix/late-entry protection,
final-song extension, preparation isolation, competing queue edits and changed
recipe refusal. Main-window tests cover both button entry points; IPC tests cover
the unsaved-graph quit guard. An existing search-focus test now explicitly sends
its fixture's missing trackChanged notification rather than depending on the
30 Hz display timer to enable the BPM field. No production keyboard behavior
was changed by this task.

Full build, all 55 CTests (serial), focused tests and diff whitespace checks
pass. Isolated selftest passed in
`/tmp/gravitino-set-planner-selftest.3Nbfzg`; compact 1100×760 offscreen visual QA
is `/tmp/gravitino-set-planner-qa.png`. Physical live/headphone routing and a
long gig rehearsal still need user audition. Usage and schema notes are in
`docs/SET_PLANNER.md` and architecture documentation.

No real transition, audio, grid or cue was edited. Pre-existing keyboard/search
work remains intact and uncommitted. No commit or push requested/performed.
Gravitino was found running as PID 90658 during final checks; it was NOT stopped
or restarted. Save work and relaunch to activate the final build.

### 2026-10-16 — WER / UIO transport and keyboard Shift hot-cue removal

Latest mapping supersedes QWE/IOP below: W/E/R = left back 8 / play-pause /
forward 8 beats; U/I/O = right back 8 / play-pause / forward 8. Pad keys remain
ASDFZXCV and JKL;M,./. Keyboard Shift + a pad key now requests song hot-cue
removal in HOT CUE mode through the existing right-click removal path (including
the preparation workspace's legacy-transition dependency warning). It never
triggers playback. Shifted :<>? symbols resolve to the right deck's ;,./ pads.
Other modifiers, text fields/dialogs, exclusive preview, held pads and repeated
key-downs cannot erase cues. Other banks, including temporary CUSTOM, are
untouched. Shared key mappings update transport hints; hot-cue tooltips now
show the actual Shift+key shortcut. MIDI behavior is unchanged.

Build, isolated selftest and diff whitespace checks pass. Full serial CTest:
52/53 passed initially; the existing timer-sensitive replay progress assertion
failed once, then `test_transition_replay` passed three isolated consecutive
runs. UI regressions cover all 16 clears in both workspaces, no audio gestures,
punctuation, typing/modifier/preview isolation, held-pad safety, temporary cue
preservation, and remapped transport/latching/search-focus behavior.

No real song, cue, grid or transition file was edited by this task. No commit or
push. The preceding search-focus build was restarted in PID 80353; that process
now has the transition editor open, so this newer build was NOT restarted.
Ask the user to save/close the editor before activating these latest changes.

### 2026-10-16 — Escape / click-away from library search

Escape now returns focus from library search to the main performance window
without clearing the text/filter. Outside clicks also release search focus,
including NoFocus pads, labels and library tabs; the clicked control still
receives its action. Both Preparation and Live libraries use the same opt-in
property, including the Transitions tab. The embedded clear button and clicks
inside search keep typing focus; other fields, dialogs and popups retain their
normal input behavior. The search tooltip documents how to leave it.

Full build, all 53 CTests (serial), isolated selftest and diff whitespace checks
pass. The first parallel run had a timing-sensitive `test_transition_preview`
underrun/sample comparison failure; the complete serial rerun passed, with no
audio-engine edits. New UI regressions exercise Escape, click-away, preserved
filter text, real pad clicks, clear-button focus, transition searches and BPM
editing in both workspaces. No user song/grid/cue/transition data changed. No
commit, push or app restart was requested/performed; relaunch activates this
patch together with the preceding keyboard mapping changes.

### 2026-10-16 — QWE / IOP transport and two eight-pad keyboard banks

Main-deck transport now uses Q/W/E (back 8 / play-pause / forward 8) on
the left and I/O/P on the right. ASDFZXCV and JKL;M,./ trigger pads 1–8
in each visible deck's selected bank, including normal/temporary CUSTOM.
`DeckKeyboard.h` shares mappings with play/jump/pad tooltips. Keyboard pad
press/release uses the existing DeckWidget handler and ControlBus, preserving
hold-preview, cue setting, saved loops/FX, gesture recording and live/prep routing.
PLAY during a held cue now latches rather than toggling the preview off.

Held-key repeat is suppressed, including synthetic repeat releases. Real
key-up releases the originating pad despite modifier changes; native identity
handles shifted punctuation. Focus changes to typing/other windows, app/window
deactivation/hide, workspace changes and shutdown release keyboard-owned holds.
Pad state signals clear stale ownership after bank/track changes so a late
key-up cannot release a new mouse/controller hold. Already-held pads are not
claimed. Text/numeric/combo fields, dialogs/popups, the editor and exclusive
preview keep their existing keyboard behavior. No hardware mapping changed.

Full build, all 53 CTests (including native accessibility), isolated selftest
and `git diff --check` pass. Regression tests cover all sixteen pad keys and
tooltips, new transport, both-deck latching, recorded gesture hints, CUSTOM
cue isolation, auto-repeat, modifier/punctuation releases, focus/window/bank/
track/workspace cleanup and live/preparation/preview isolation. Selftest
artifacts: `/tmp/gravitino-keyboard-selftest.OYz0wz`.

No real song, grid, cue or transition file was changed. No commit/push/restart
requested or performed in this turn; the rebuilt shortcuts take effect after
relaunch. Save/close any editor work before a later requested restart.

### 2026-10-15 — Editor audio selectors and reusable song variants

First checkpointed all accumulated software work as `87a760f` after rebuilding
and passing the then-current 52 CTests. No push requested/performed. User music,
transition files and tmp/ were not included.

The editor now exposes **OUT / SAMPLE — Choose…** and **IN — Choose…** above
the timeline. The searchable chooser distinguishes compatible encodes (local
editor choice only; no recipe/default changes) from different-song/entry reuse
(undoable variant, new UUID, forced Save As). Filenames and full-path tooltips
distinguish duplicate titles. Unready selections can be prioritized for analysis.
Pending fields must be applied/discarded first; cancel makes no changes.

`TransitionRetarget` shifts only the chosen side's canonical source coordinates,
including temporary cues/loops and outgoing tone/sustain regions, and rescales
native tempo ratios to preserve playback BPM. Timeline/note timing, non-tempo
values, semantic IDs, unknown data and the other endpoint remain intact. Unsupported
ratios fail validation rather than clipping. Different songs are never declared
equivalent; users must review musical phrasing and sample boundaries. Legacy
recipes must first be saved as portable copies.

Selected audio feeds the waveforms, outgoing sampler and unchanged preview engine;
switching stops preview safely, invalidates affected stems and never loads live
decks. Session choices survive edits and Undo/Redo. A saved new copy receives
local bindings/defaults for exactly the auditioned registered assets, without
altering the original transition's binding/preferences. Drafts retain the source
UUID as their lookup key across variant identity changes and save local audio
choices; ready, validated choices are restored on recovery. Tests can isolate
drafts with `GRAVITINO_DRAFTS_DIR`.

Verification: full build, all 53 CTests (including native accessibility), isolated
selftest and diff check. New tests cover retargeted coordinates/BPM, preserved
actions/notes/unknowns, unsupported input rejection, duplicate titles, compatibility
filtering, Cancel, Undo/Redo, recovery, Save As/default persistence and untouched
original recipe/cues/catalog before explicit save. Real preview-ring samples are
compared with a separate playback graph using both chosen assets plus tone play.
Compact editor/chooser screenshots checked at `/tmp/gravitino-editor-audio-selectors.png`
and `/tmp/gravitino-editor-song-chooser.png`; selftest output is isolated under
`/tmp/gravitino-editor-audio-selftest.vVKxWa`.

No actual transition, song, grid, cue or catalog preference was changed. No app
restart requested/performed: the existing running process still has the prior
build, and its editor/preview may be open. Do not interrupt it without checking.

### 2026-10-15 — Alternate-file suggestions and local default audio

Read-only inspection confirmed `legit price tag -> umbrella` has two correctly
bound local assets for each endpoint. The transition library's playing-FROM
priority still called legacy `isReliableTrackMatch(matchTrack(...))`, ignoring
those confirmed bindings. It now uses `TransitionStore::matchesEndpoint`, like
loading/preflight. Proxy identity includes path/song ID and a binding revision,
so new alignment bindings refresh suggestions without stopping/reloading a deck.
Ordinary progress updates do not trigger binding-related re-sorts.

Right-click transition → **Default audio…** opens independent outgoing/incoming
choices, plus Ask to clear each preference. Paths distinguish same-title encodes.
Preferences are stored only in catalog `preferredAssets`, keyed by transition
UUID and role; both save atomically after compatibility/stale-catalog checks.
Relocation follows moved paths; missing defaults are explained and do not block
loading another compatible file. Cancel has no persistence effect. A compatible
playing outgoing deck always wins over the default. Editor resolution queues and
waits for an unloaded preferred asset rather than previewing a different encode.
Set planning honors defaults unless an explicit set asset overrides them; a
shared song with conflicting endpoint defaults still requires selection.

Full build, all 52 CTests (including native accessibility), isolated selftest,
and `git diff --check` pass. Regression coverage includes both sort directions,
new binding while already playing, independent defaults/save/reload/cancel,
missing files, relocation, incompatible selection rejection, stale catalog,
recipe byte preservation, editor delayed preparation and explicit/conflicting
set choices. Dialog screenshot checked at `/tmp/gravitino-default-audio-test.png`.
Selftest output: `/tmp/gravitino-audio-preferences-selftest.nTjacO`.

No real transition/song/grid/cue/catalog preferences were changed by this task.
No commit/push. Existing dirty work retained. Did not restart: the running app
(PID 56887 at the last check) has an editor and preview open. Save/close editor
work before a later requested restart; this build is not active in that process.

### 2026-10-15 — Alignment checks transition coverage, not matching song lengths

User correctly objected that Umbrella's longer ending should not disable Save.
Removed the whole-song remaining-length test from `calculateAudioAlignment`.
New derived `AudioAlignmentCoverage` follows the existing editor transport trace
for all matching portable endpoint roles and includes tone-play sample regions.
Save checks those required original-audio ranges at the proposed replacement
offset, with one-frame boundary tolerance. Repeated loops consume loop source,
not their expanded playback duration; paused cursors/unused pads are excluded.
Existing original EOF silence is not invented as required audio. Incompatible
BPM, changed identity/grid/catalog and conflicting binding protections remain.
One landmark cannot prove acoustic correspondence: the checkbox now explicitly
confirms aligned music throughout the used transition sections. Auto matching
and all transition schemas are unchanged. Extremely large/unsupported trace
work is refused explicitly rather than hanging the GUI.

The dialog caches requirements while dragging, invalidates on grid/store
changes, previews the proposed grid even when coverage fails and names the
transition/role plus needed/available seconds. The save path recomputes coverage
before any writes. Both longer and shorter endings are allowed when covered.

Full build, all 52 CTests, isolated selftest and diff check pass. Added regressions
for the Umbrella-length case, shorter tails, missing source/negative mapping,
delayed cue/play, initial and semantic saved loops/exit, jumps, tempo and tone
slices, GUI Save enablement, and byte-preserved files after rejection. Visually
checked `/tmp/gravitino-alignment-coverage.png`; selftest output is isolated under
`/tmp/gravitino-alignment-coverage-selftest.JsTApp`. No actual song, grid, cue,
transition or catalog was modified. No commit/push. Existing dirty work retained.
The running GUI (PID 54555) still has the prior build. Restart is pending user
confirmation to close the alignment dialog without losing their chosen points.
Do not claim the new Save rule is active in that already-running process.

### 2026-10-15 — Preparation output works before Live Queue starts

Diagnosed silence with AirPods as MASTER and External Headphones as preparation:
the full-mix monitor and editor audition ring were gated on a live-program lease.
Removed that dependency. With no channel headphone CUE selected, preparation
always receives the post-fader mix; private editor/alignment audition feeds that
route as well. Explicit CUE overrides, shared-output no-doubling, muted FLX4
phones, live-program isolation and the recording tap remain intact. Ordinary
non-queue MASTER playback/audition is intentionally unchanged, not muted by
selecting a preparation device. Settings tooltips explain the distinction.

Added an internal headless split-output seam exercising the real primary mixer
and secondary ring consumer. Regression tests reproduced the silence before
the fix and cover two-deck/fader mixing, once-only transport advancement, PFL
overrides, preview routing before/during/after live ownership, muted phones and
both alignment Listen buttons. Full build, all 52 CTests (including native
accessibility), isolated selftest and diff check pass. Selftest artifacts are
under `/tmp/gravitino-prep-routing-selftest.QzRrjJ`. Save alignment still
requires ready files, compatible grids/remaining lengths and the explicit
same-arrangement checkbox. Native accessibility inspection confirmed it is
checked, both Umbrella files are ready with matching BPM, but the remaining-
length guard rejects them: original duration 254.188854 s at landmark
1.205349 s; replacement duration 275.992396 s at landmark 0.338371 s. This
22.670520 s tail difference exceeds the 5.083777 s tolerance. It does not alone
prove a structural difference near a transition; no override or binding was
applied. User was told the exact reason and subsequently authorized restart.
Confirmed only the main window remained, saved queue/diagnostics in
`/tmp/gravitino-prep-routing-restart.2hnj9d/`, gracefully quit PID 47085 and
launched the rebuilt binary with `open -a /Users/fish/gravitino/build/gravitino`.
New PID 54555 initially blocked before creating its window/IPC: the startup
sample showed `TrackLibrary::refreshFolders` waiting in `opendir`, and tccd
logged `AUTHREQ_PROMPTING` for `kTCCServiceMediaLibrary` after the rebuilt code
hash invalidated the old permission. The user approved the music-access prompt;
startup/IPC now work and the updated GUI is running. Restored the 50-transition
“corridor party” queue from that backup: ready, no errors or warnings, playback
left stopped. AirPods have reappeared in macOS; External Headphones and FLX4 are
still absent. Output preferences are retained and no fallback was selected.
Restart and queue restoration are complete; testing the physical preparation
output requires reconnecting the selected headphones. The user has reopened
the alignment dialog; do not interrupt their editing.
No song, grid, cue, transition or audio-output preference was changed by this
patch. Preserve all pre-existing uncommitted work.

### 2026-10-15 — Replacement audio alignment and main-deck keyboard controls

Added **Align replacement audio…** to song menus and portable transition
endpoint submenus. The dialog has stacked band/PCM waveforms, overview seeking,
fine zoom/drag/scroll, exact seconds/canonical beats, a transition-start shortcut,
and independent A/B audition. User-confirmed same-arrangement alignment transfers
the trusted effective BPM and grid phase to the replacement and records local
endpoint bindings. Originals, recipes and permanent cue/loop seconds are not
rewritten. Conflicting arrangements/bindings and changed audio/grid/catalog data
fail closed. Prior replacement cache/catalog bytes are backed up; a catalog-save
failure restores the cache. Aligned assets outside the music root remain
discoverable after restart. Legacy .gvt keeps its original assets; use portable
.transition files for replacements. No user's actual files were transplanted.

Added non-repeating main-window keys: S/K toggle left/right play/pause; A/D and
J/L jump the corresponding deck -8/+8 beats. They follow the visible workspace's
ControlBus, including normal live takeover, and ignore typing/edit fields,
modifiers, popups, other windows and exclusive preview. Tooltips/README describe
the keys. No hardware mapping or scratch behavior changed.

Full build, all 52 CTests (including native accessibility), isolated selftest and
diff check pass. New replacement test verifies rendered-sample equivalence even
across loop wraps, negative/fractional mapping, grid phase, local-only persistence,
export profiles, outside-root discovery, Cancel, A/B lease cleanup, stale-state
refusal and rollback. Keyboard regressions cover both workspaces and typing/
preview/repeat suppression. Inspected the fixture dialog image at
`/tmp/gravitino-audio-alignment.png`; selftest outputs are isolated under
`/tmp/gravitino-alignment-selftest.W8DArv`.

User requested restart. Initial graceful quit correctly refused while the
editor was open; after the user confirmed saving/closing it, saved a fresh queue
copy in `/tmp/gravitino-alignment-restart.my8ien/queue.json`, quit via IPC and
reopened the new build with `open -a /Users/fish/gravitino/build/gravitino`.
IPC confirmed PID 47085. Restored the 50-transition “corridor party” queue without
starting playback; queue validation reported ready with no errors/warnings.
Earlier diagnostics remain under `/tmp/gravitino-alignment-restart.NxiTUC/`.
No commit/push requested; the extensive pre-existing dirty work was preserved.

### 2026-10-11 — Export reads the saved effective beat grid

Diagnosed Stereo Love → On the Floor sounding different in the commute export.
Captured `/tmp/gravitino-stereo-love-export-20261011-before.json` before any
playback changes. The embedded exported recipe is byte-identical to the current
recipe, but the manifest used On the Floor beat zero at 26.492868887060343 s;
the editor's saved cache and current playback use 4.33902273321419 s, exactly
48 beats earlier at 130 BPM. The correct cache predates the export. This was
already present in the original render, before MP3 → M4A conversion. All other
73 exported song grids match the current saved grids.

`persistBeatGrid` saves editor corrections into the cache; the catalog can
retain its older grid until the track next loads. `readSetCatalog` now prefers
the valid effective cache BPM/anchor when its path and nonempty asset SHA-256
match the catalog. Catalog arrangement IDs/offsets remain authoritative;
unverified or malformed cache grids retain the catalog profile. Lookup is
read-only and metadata-only; decoding still checks the actual audio identity.
No user recipe, permanent grid/cue/loop, catalog or source audio was changed.

The persistence regression reproduced six failures before the fix and now
passes without rescanning, including saves from a stale deck instance. It also
checks mismatched/missing hashes, wrong paths, invalid grids, read-only cache
and catalog behavior, and no PCM decoding. Build, all 51 CTests, isolated
selftest and the 73-transition read-only set plan pass; diff check is clean.
Logs: `/tmp/gravitino-export-grid-*`. Existing GUI PID 82730 was left running;
the rebuilt fix applies on its next launch. **User explicitly postponed export
while rearranging the set. Do not regenerate the set until requested.**
No export, app restart, commit or push performed for this fix.

### 2026-10-10 — Explicit shared live/preparation output

Diagnosed user's silent preparation after live pause/stop: live routing remains
leased and automatic FLX4 preparation has no endpoint with AirPods-only output.
Evidence captured before changes in
`/tmp/gravitino-prep-routing-20261010-before.json` (GUI PID 65323).
Added `__master__` / Same as main output in Settings and Live Queue, and enabled
choosing the same named device for both. One primary callback sums audition
with live playback only after explicit sharing; no competing second stream,
double prep signal, callback allocation/lock, or fallback from disconnected
separate preparation devices. The logical live recording bus excludes audition.
Warnings appear in Settings, the queue and live status; muted prep PLAY gives
an actionable message and editor status now shows its actual destination.
The pinned API and IPC routing observation are documented in ARCHITECTURE/IPC.

Build, all 51 CTests, selftest and diff check pass. Regressions cover actual
paused LiveSet + prep PLAY, editor preview, non-doubled normal playback,
recorded program isolation, clipping bounds, null-backend same-device selection
and reconnection, menu/queue settings and diagnostics. Shared queue layout
reviewed at `/tmp/gravitino-shared-output-queue.png`; verification logs use
`/tmp/gravitino-shared-output-*`. Current PID 65323 is actively playing the live
queue again; it was not restarted or interrupted. The rebuilt binary and
start-paused loading behavior are ready for next launch. Do not use old deck
snapshots for restoration. No musical user data edits or commit/push.

### 2026-10-10 — Start auto loading paused; commute MP3 export and audit

Every TrackLibrary now starts with auto loading paused, including when an older
version persisted Resume. Pause/Resume is session-only; explicit LOAD and
transition requests continue to work. Removed QSettings reads/writes for that
preference and updated the tooltip/API documentation. Background-analysis test
fixtures explicitly resume; the startup regression covers old saved Resume,
paused scans/imports, manual LOAD, resume/cancel and another session starting
paused while the first remains resumed. Build, all 51 CTests, selftest and
diff checks pass (`/tmp/gravitino-commute-*` logs).

Exported `/Users/fish/Music/commute.set.json` from an isolated 73-recipe snapshot
to `/Users/fish/Music/Gravitino/Recordings/commute-20261010-201942/commute.mp3`:
74 songs, 10666.751 seconds, 320 kbps stereo / 48 kHz. Companion transition
timestamps preserve authored names; chapters use rendered frame positions.
Full settings audit and CSV are alongside it. Major findings: The Nights
fader 0.347, Can't Hold Us low EQ 0, Gasolina high EQ 0.777. Smaller offsets
and 11 sub-0.1 BPM differences are reported; no source musical changes.
Saved filename/title mismatch (`commute` / `f1`) only corrected on export.
No repeated songs or planner restart boundaries. All 74 source file hashes
unchanged at export verification. WAV render peak 0.925157; no silence below
-60 dBFS lasting two seconds. Preserve the export manifest/source snapshot.
Final MP3 fully decoded without errors, with 74 ordered chapter names/times
verified against the manifest. The task's temporary WAV was removed.

Current GUI PID 65323 is actively playing the live queue and already has
auto loading paused. It was left running; new launch semantics are built for
the next launch. Earlier stopped-deck snapshots are stale. Always capture
fresh state/queue before any restart. No commit/push; prior changes preserved.

### 2026-10-10 — Live queue search, jog scroll and CUSTOM loop jump-back

Added independent Search live queue with transition-name / song-title matching
and result counts. Hiding rows preserves the full set and real indices; hidden
selections cannot be cut/copied/removed/dragged, search survives refresh/edit,
and no-match Play leaves current playback running. Filter-aware drag insertion
lines and fade markers skip hidden rows. JogWheelWidget now accepts both mouse
angle deltas (10 ms/notch) and high-resolution pixel deltas (0.2 ms/pixel), with
ControlBus scratch events and no platter touch or transport pause.

NORMAL/TRANSITION CUSTOM loop pads now jump exactly to IN when clicked while
playing at/past OUT, then keep looping after release. Before/inside and stopped
preview semantics remain intact. The UI emits the existing Stop/loop/Play
gesture, preserving old recipe arm semantics and portable recording/replay;
no permanent user loop/cue edits or new control/schema fields.

Build and focused queue/UI tests pass, including real mouse-pad capture →
portable serialize/parse → replay, fractional loop bounds, first-past-OUT,
wheel/trackpad transport behavior, filtered cut/paste/drag and no-match live
play. All 51 CTests, selftest and diff checks pass. Compact queue layout reviewed
at `/tmp/gravitino-queue-jog-layout.png`; logs use `/tmp/gravitino-queue-jog-*`.
Rebuilt app is ready for the next launch. App PID 59666 was playing Feel This
Moment, with Down on the other deck, so its session was left running and does
not yet have these latest changes. Do not restore earlier Safe And Sound /
Timber snapshots. Always capture fresh state/queue before restarting.
Previous working changes preserved; no commit/push.

### 2026-10-10 — Snap Off, persistent loading pause, incremental folder reopening

Fixed the initial selector/timeline mismatch: both default to zero snap and
the editor explicitly synchronizes the timeline when building it. Regression
clicks the ruler before any selector change and verifies fractional position,
then verifies 1/16 still snaps when selected.

Library now exposes Pause/Resume auto loading beside Clear long audio from RAM.
The setting persists across launches; queued scans/imports wait while explicit
LOAD/transition requests still run. Background workers cancel cooperatively
using per-job tokens, discard stale callbacks, and requeue without reporting
false failures or incrementing completion counts. Manual jobs and ready audio
remain intact, including LOAD arriving during cancellation. Reopening the same
normalized root inserts only unseen paths without resetting rows, active jobs,
selection, pending LOAD or cleared long recordings. Different-root scans keep
their prior cancellation/reset semantics. Pinned APIs documented in ARCHITECTURE.

Build, focused library/UI tests, all 51 CTests, selftest and diff checks pass.
Persistence/cache-identity fixtures explicitly change roots for their disk
reload checks, preserving coverage now that same-root reopen is incremental.
The folder-worker test likewise explicitly forces a cancelled generation.
Compact library screenshot verified at `/tmp/gravitino-auto-loading-library.png`;
logs use `/tmp/gravitino-auto-loading-*`. Rebuilt `build/gravitino` is ready for
the next launch through the existing app wrapper. Current app PID 30282 is
actively being used (Safe And Sound / Timber), so it was left running; these
changes are not yet active in that process. Do not restart without rechecking
playback/editor/recording and saving fresh state/queue.
User subsequently authorized restart: completed in PID 59666. Fresh 48-entry
queue document restored exactly; Safe And Sound / Timber decks, saved track
metadata, stopped transport positions, BPM, mixer and stem controls verified
against the immediate pre-restart snapshot. Reopened the clean saved
“timber -> safe and sound” editor with Snap Off; new Pause auto loading control
verified in the running app. Snapshots: directory named by
`/tmp/gravitino-restart-workdir.txt`. Earlier restart-pending notes are superseded.
**All older session restoration instructions below are stale**: user continued
working after approving Music access. Never restore the old 47/43/58-entry sets.
No musical user-data edits or commit/push; previous working changes preserved.

### 2026-10-10 — Long audio on demand and RAM release

User defines long as strictly >10 minutes. TrackLibrary now checks cache/header
metadata before background decoding, deferring long recordings until explicit
LOAD/transition selection. Import alone also defers; exactly 10 minutes is still
loaded normally. Metadata remains visible and searchable. The Library button
“Clear long audio from RAM” releases uniquely owned long PCM/overview buffers,
retains verified metadata and skips any shared deck/editor/worker references.
Reports cleared count, bytes freed and in-use count. No audio/cue/grid/recipe
or persisted cache/catalog edits during eviction. Pinned TrackLibrary additions
are documented in ARCHITECTURE; musical controls/audio callback are unchanged.
Final build, all 51 CTests, selftest and diff checks pass. Regressions cover
threshold boundaries, import, real header detection, manual loading (including a
request during probing), reference protection, clearing/reloading, metadata
preservation, cache identity and layout. Compact library screenshot checked at
`/tmp/gravitino-long-audio-library.png`; saved recipe hashes are unchanged.
Fresh pre-restart state/47-entry queue are preserved under the directory in
`/tmp/gravitino-long-audio-workdir.txt`. Old app quit safely with no playback,
editor or recording; system swap fell from ~20 GB to ~1.8 GB. Final app PID 30282
is waiting on renewed macOS MediaLibrary permission. The user was asked to click
Allow because CUA blocks UserNotificationCenter for safety reasons. When IPC is
ready, restore `queue-before.set.json` only if this fresh app's queue is still
empty; verify its document against `queue-before.json`. Restore the latest
Taylor Swift / Avicii stopped decks and controls from `state-before.json` via
normal UI loading + ControlBus, not older Boombayah/Gentleman snapshots. Native
button/startup-deferred verification and session restoration remain pending.

Resource diagnosis found PID 22253 at ~36 GB footprint and ~20 GB system swap:
350 decoded recordings totaled 34.6 GiB PCM; 11 >10-minute tracks were 13 GiB.
The latest user queue had 43 entries, with Boombayah/Gentleman stopped. **Do not
restore the older 58-entry snapshot below**: the user has continued editing.
Latest diagnostic evidence is in `/tmp/gravitino-resource-workdir.txt`; take a
fresh session snapshot before restart. Logs: `/tmp/gravitino-long-audio-*.log`.
No commit/push; prior working changes preserved.

### 2026-10-10 — Queue selection tools, suggestion order and BPM comparison

Live Queue suggestions now rank Y→*, *→X, X→*, *→Y for the focused X→Y entry.
Extended selection supports Shift ranges, Cmd/Ctrl individual rows, group drag,
remove and Cut/Copy/Paste buttons, context actions and queue-scoped shortcuts.
Paste preserves original order and inserts after the last selected row (or at
the end with no selection). Protected live entries reject whole-group changes;
failed cuts preserve the prior queue and clipboard. Red repeat warnings count
separate plays using recording identities, without double-counting ordinary
handoffs. Native BPM is visible beside the editable playback BPM, separated by
an arrow; saved grids remain unchanged. No recipe/schema/audio changes.

Focused GUI tests pass, covering all suggestion ranks, group mouse dragging,
noncontiguous cut/paste, empty-queue paste, clipboard replacement, live edit
rollback/protection, repeat/restart/title-collision warnings and both BPM labels.
The final build, all 51 CTests, selftest and diff checks pass, including the
alias-bridging repeat warning regression. Native launch is waiting on macOS
MediaLibrary permission after rebuilding the binary. CUA cannot access
UserNotificationCenter for safety reasons; user was asked to click Allow.
Latest stopped session (58-entry queue, Boombayah/Gentleman decks) is backed up
under the directory recorded in `/tmp/gravitino-queue-tools-workdir.txt`. Restore
`queue-before.set.json` via IPC when startup completes, verify document equality,
and restore `state-before.json` deck controls/positions through UI + ControlBus.
The stale startup was terminated before any data was restored; the final
verified build has been launched and is waiting on that permission. No musical
data has been edited. Prior working edits are preserved; no commit/push.
Logs: `/tmp/gravitino-queue-tools-*.log`.

### 2026-10-10 — Type an exact playback BPM on either deck

Replaced the effective-BPM text with a labeled editable number on each deck.
First click selects the number; Enter/click-away applies; Escape cancels. Native
BPM remains in the tooltip. Uses existing Tempo ControlBus dispatch and exact
BPM/native-BPM division within engine bounds, independent of fader range; no
grid/cue/loop edits. Timer/MIDI/replay mirroring preserves in-progress text and
never commits an unedited rounded value. Song/grid changes discard stale edits.
UI regressions cover precise values, both decks, Enter/blur/Escape, invalid input,
controller/replay mirroring, stale drafts and untouched grid/cue/loop metadata.
Build, all 51 CTests, selftest and diff checks passed. Updated app PID 19482 is
running. Native entry of 127.3 BPM verified through the visible field and IPC;
both deck fields visually checked. Restarted only after playback stopped and
no editor/recording was open. Restored the exact latest 32-entry queue, then the
previous two songs, tempo ratios, mixer controls and stopped playhead positions.
Existing recipe hashes unchanged. Evidence/state/queue snapshots are under the
directory in `/tmp/gravitino-typed-bpm-workdir.txt`; logs use the same /tmp prefix.
No commit/push; prior working edits preserved.

### 2026-10-10 — Display authored transition names

User wants their saved names to distinguish attempts for the same song pair.
Live Queue / Record Set play-order rows now show the exact saved name; endpoint
titles remain in tooltips, including when a stem/fade warning is present. The
library's Transition column is first. Queue/available/library labels elide in
the middle to keep attempt suffixes visible. No recipe/playback changes.
Build, all 51 CTests, selftest and diff checks passed. Compact queue screenshot
and running native queue verified: exact saved names, including attempt 2/3.
Restarted safely with no editor/recording/playback active; PID 18292 runs the
update. Restored the freshly captured 26-entry queue with exact document equality
(user has continued editing it afterward). All recipe hashes unchanged. No
commit/push. Queue/state snapshots and hashes are in the directory recorded by
`/tmp/gravitino-transition-names-workdir.txt`. Existing working edits preserved.

### 2026-10-09 — Attempt 3: separate drum hit and immediate loop starts

User corrected the musical intent: 4→2→1 uses Doja's original 192–196 section;
½ beat must use a DIFFERENT drum hit at canonical 193.44626227343747. Preserved
the latest open draft first (user had restored a second loop and changed timing).
Same recipe now has second-loop end 193.94626227343747, and both outgoing loop
starts use same-beat Stop → loop press → Play → release. This jumps to IN exactly,
then latches, instead of merely arming and waiting for the playing song to arrive.
First launch stays +37.25; second stays +53.99072265625. Halves +46/+46.5, incoming
exit +45.25, outgoing exit +53.25, fader +57.25→58.5, Stop +59 and end +65.798999198
are preserved, as are all cues, anchors, grids and initial setup. Supersedes the
previous assumption that the ½-beat section was another halve of the first loop.
Backup: `~/.gravitino/backups/attempt3-drum-trigger-20261009-atxf1w8i/`.

Add loop now defaults to explicit Jump to Loop IN, with a separate Wait for song
to reach IN (arm) mode. Only Jump emits same-beat Stop before press/Play/release;
arm retains existing saved-loop behavior and refuses already-passed sections.
Event wording/help no longer misleadingly promises a jump from a raw loop pad.
No new serialized control or capability. Actual-engine tests exposed a boundary
bug: seconds→frames→seconds can round a fractional IN one ULP below itself and
exit the loop. `Deck::seekSec` now compares destination and boundaries in frame
coordinates, retaining the existing half-open range and outside-seek behavior.
No audio-thread allocation/lock or grid/cue changes.

Build, all 51 CTests and selftest pass. New UI/real-player regressions cover jumps
ahead/back to fractional IN, outgoing/incoming, key lock on/off, precise initial
position, latch and repeat; explicit arm remains non-seeking. Candidate transport
confirms exact source 193.44626227343747 at +53.99072265625 and .5-beat repetition.
Shared-engine render is finite, peak .873, no clipping; dialog visually checked.
Technical checks only, no subjective listening claim. New preview in Recordings:
`doja-industry-baby-attempt-3-exact-drum-trigger-20261009.mp3`.
Evidence/receipt: `/tmp/gravitino-attempt3-drum-trigger-20261009/`.
Restarted the latest build (PID 14962) after saving queue/diagnostics and safely
closing the clean editor with all playback stopped. Restored the exact 28-entry
f1 queue and verified document equality. Startup/IPC and native UI are working;
the earlier permission/startup blocker below is resolved. Reopened attempt 3,
verified its saved events, and checked the Jump default and separate Wait/arm
choice in the running Add loop dialog. Cancel left Save disabled; the repaired
editor remains open. No commit/push.

### 2026-10-09 — Multiple-loop authoring and Doja → Industry Baby attempt 3

User authorized repairing this attempt and making multiple loops easier. Saved
and backed up the newer open editor draft before editing. The separate 0.458-beat
Doja loop is replaced by one source section (192–196) shortened 4→2→1→½ using
Loop Halve. Industry Baby starts from its existing 0–4 intro with press/PLAY/
release at +13.862893, exits on +37.862893; Doja drops vocals/melody there, halves
at +45.862893/+47.862893/+49.862893, fades over +51.862893–53.862893 and stops.
End +65.798999198, grids, anchors, initial state, cue positions and both remaining
loop source ranges stay unchanged. Only this recipe changed during atomic save;
originals and receipt: `~/.gravitino/backups/attempt3-loops-20261009-38wonvk_/`.

Editor now has a Loop sequence section and toolbar shortcut: derived stages show
song, start/end, repeat length, what happens next and source details (including
armed/held/stopped state). At-time ½ length / 2× length / Exit actions are undoable
and reuse the active loop. Add loop has ¼/½ presets, After last loop and Until next
action. Same-song replacement is explicit; conflicting existing transport actions
block creation with the actual action/time. Boundary exits precede existing next
loop presses, preventing a stale exit from cancelling an adjacent loop. Different
songs remain independent. Semantic loop actions are named Start loop / Release
loop pad instead of Transition Cue 1. No runtime control/schema changes; the
transport trace exposes existing active-loop bounds for UI derivation only.

Build, all 51 CTests and selftest pass. Regressions cover overlapping/independent
songs, old exits, adjacent loops, half-beat presets, repeated shortening and Undo.
1100×760 sequence and dialog screenshots checked. Saved-candidate transport checks
confirm all four lengths, latched incoming playback and correct tail deck state;
shared-engine render finite, peak .865, no clipping. Technical validation only;
subjective listening remains with the user. Preview in Recordings:
`doja-industry-baby-attempt-3-loop-repair-20261009.mp3`.
Evidence: `/tmp/gravitino-attempt3-loops-20261009/` and matching `/tmp/gravitino-attempt3-*`
build/test logs. No commit/push. Existing unrelated working changes preserved.
Recipe was read back by the clean editor, then safely closed; all decks were
stopped and IPC quit succeeded. Updated binary PID 11563 is currently blocked
in `TrackLibrary::refreshFolders` opening `~/Music/Music`, before UI/IPC startup.
macOS TCC logs confirm a new MediaLibrary permission prompt for the rebuilt
binary (new code hash). User has been asked to dismiss Allow/Don't Allow; do not
change permissions behind the prompt. Restore exact 28-entry `f1` queue from
`queue-before-restart.json` in the evidence directory once IPC starts, verify
queue document equality, then reopen attempt 3 and its Loop sequence section.
Native verification of the new controls is pending that OS prompt; automated
UI/transport/audio validation is already complete.

### 2026-10-09 — One-step loop creation in Transition Editor

User found adding song loops difficult. Replaced the endpoint-only `+ Loop`
prompt (which created an unused definition) with a single Add loop dialog,
also reachable directly from the toolbar. Choose song, transition start,
source IN, loop length (1/2/4/8 presets or custom), repeat duration and label.
IN defaults to the transport's actual song position, including earlier cues
and loops; manual override and definition-only creation remain available.
Scheduled creation adds the definition, press/release, any necessary PLAY latch
and exit in one Undo command, extending the authored end only when needed.
The transport trace now exposes held-preview state so an incoming song already
playing is never accidentally re-seeked, while stopped/held-pad playback is
latched correctly. Source bounds, shared eight-pad limit, finite coordinates
and serialization are validated; existing transport interruptions are explained.
Cancel is inert and only the normal Save writes the working transition.

Build, all 51 CTests and selftest passed, followed by the final UI regression
after compact spin formatting. Tests cover cue-derived positions, held/stopped/
already-playing decks, repeated transport then exit, no incoming reseek,
definition-only, Cancel, Undo, invalid coordinates, full pads and unchanged
saved fixture bytes. Dialog render visually checked in
`/tmp/gravitino-loop-editor-20261009/add-loop-final.png`.
Restarted only after the editor closed and all decks stopped; exact current
28-entry queue restored and verified. New toolbar action verified in the running
editor. No user recipe, grid, cue or saved-loop edit made for this feature task;
no commit/push. Build/logs/diagnostics are in the same temporary directory.

### 2026-10-09 — Smooth tone glide/filter and Can't Hold Us → The Hum

User expanded the pitch-only task to authorize timing changes: continuously
slide C4→F3 in the existing sampler's key labels, hold F3, high-pass it, then
launch The Hum from canonical beat 232. The root remains 60 (the source's
actual lead is B3); this explicitly follows the user's piano-roll labels.
Saved the user's newer stepped draft before editing. The same recipe now has
nine C4 hits at transition 8–11.75, one crossfaded vowel hold at 12–28.5,
smoothstep glide 12–16, unfiltered F3 hold 16–24, and 20→6000 Hz high-pass
24–28. The Hum launches at transition 28 from its unchanged cue 232; incoming
tempo matches 138.156187 BPM, fader .8→1 over 28–32, outgoing stops at 32,
authored end 36. Source slice, root, endpoints, cue/loop definitions and song
grids stay unchanged. Only the requested recipe changed during atomic save.

Added optional `tone_play.filter` / `tone-play-filter.v1` for high-pass/low-pass
sweeps on the sampler bus including holds and effect tails; exact bypass before
the start, logarithmic frequency motion, short wet entry and fixed 16-sample
coefficient cadence. Added optional `pitch_glide.curve: smooth` /
`tone-play-glide-curve.v1`, Curve and Hold target controls, matching piano-roll
drawing and a full-length Preview hold. Absent features retain legacy behavior;
unknown fields, validation, capability guards and Undo are covered.

During this work the user reported Live Queue / Record Set doing nothing.
Opening now removes the minimized state before showing/raising the existing
planner. Regression covers minimized/closed reopening with the same queue;
native macOS open/minimize/reopen also verified via Play order. Existing live
handoff behavior was explained, not changed: `finishTransition()` stops and
zeros the outgoing deck, keeps the incoming deck moving and advances the queue.

Build, all 51 CTests and `--selftest` pass. Shared-engine preflight/render passes,
PCM finite with peak .844; no subjective listening claim. New preview:
`Recordings/cant-hold-us-to-the-hum-smooth-glide-20261009.mp3`.
Backup: `~/.gravitino/backups/hum-glide-20261009-d92nmbg9/` (includes unsaved draft
and latest saved working version). Evidence: `/tmp/gravitino-hum-glide-20261009/`.
Restarted after all four decks stopped; restored the current 21-entry `f1` queue,
ready, and read back the exact rendered recipe through IPC. Build is running;
no commit/push. User's listening review remains pending.

### 2026-10-09 — Can't Hold Us → The Hum pitch-only edit

User rejected the initial generic descending pattern and specified The Hum
at canonical beat 232 (107.161431 seconds). Corrected the same recipe
`can-t-hold-us-the-hum-9de7.transition` (`11a0c791-b355-41af-a7eb-3f177cc20d8d`)
using the chant's stable E3 → D4 → C4 → B3 → E3 pitches. Each existing note
maps to reference beat `232 + at_beat - 10.25`; pitch slides are represented by
their stable note targets. Calibrated the sampled syllable to its dominant B3
fundamental (~246 Hz), not its E harmony or the arbitrary C4 sampler key.
Root remains 60; sampler pitches are now 53/63/61/60 (-7/+3/+1/0 semitones).
All 20 starts, durations, velocities, note order and every non-pitch recipe
byte remain identical to the user's original, including the overlapping hit.

Backup of both the user's original and rejected version:
`~/.gravitino/backups/cant-hold-us-hum-beat232-20261009-_rwt02we/`.
Set preflight and shared-engine render passed; corrected 21.11-second preview:
`Recordings/cant-hold-us-to-the-hum-beat232-corrected-20261009.mp3`.
PCM finite, peak 0.701; running-app readback confirms corrected pitches.
Other recipes/catalog/cache hashes unchanged at save. Evidence and pitch map:
`/tmp/gravitino-hum-beat232-20261009/`. The prior preview is superseded.
Technical checks and local spectral analysis only; user listening review
pending. No software change, restart, queue edit, commit or push.


### 2026-10-09 — Doja → Industry Baby instrumental tone-play draft

User chose the existing instrumental chop. Created only the separate recipe
`Transitions/doja-industry-baby-instrumental-tone-play-draft.transition`
(`a2ac7ec9-0be2-4db5-a9d5-81543361197d`). Preserved the exact full-mix slice
195.9658454358276–196.713215088306 and its C4 untransposed key. The new draft
uses an eight-beat, eleven-hit chord teaser (-5, -2, 0 semitones, resolving to
-5), tone gain .85, and 150 BPM on both decks. Outgoing entry is canonical
beat 192; original Doja fades across transition 3.75–4, tone occupies 4–12,
Industry Baby launches from its intro downbeat at 12, and authored end is 20.
Use KEY LOCK ON. The phrase is an original chord teaser, not a literal horn
transcription. No existing recipe, grid, permanent cue, loop or audio changed;
all 229 pre-existing recipes were hash-checked unchanged. Main app stays open.

Validated with the existing set planner and shared-engine offline renderer.
A 12.8-second WAV/MP3 preview is under `Recordings/Doja to Industry Baby tone play/`.
Rendered pitch check agrees within .05 semitone; tone phrase RMS is -29.00 dBFS
versus incoming intro -30.58 dBFS. MP3 peak .6552, finite/no clipping. Technical
checks only; the user's listening review is pending. Receipt, original snapshot
and full render are in `/tmp/gravitino-doja-tone-20261009/`. No software code
change, restart, commit or push.

### 2026-10-09 — UI lag / process-priority investigation

User reports slow waveforms/controls, not audio dropouts. Read-only diagnostics
captured at `/tmp/gravitino-priority-diagnostics-20261009.json`; a three-second
`sample` of PID 59692 is `/tmp/gravitino-ui-lag-sample.txt`. During library load,
the main-thread samples repeatedly enter TrackLibrary::trackReady →
rebuildTransitionGraph → SongCatalog::rebuildTransitionGraph / fingerprint
matching (667 of 1972 main-thread samples in the two dominant branches).
The app was using ~240% CPU in a separate process snapshot. Sample reported
27.3 GiB physical footprint on this 24 GiB Mac; TrackLibrary retains decoded
PCM for analyzed tracks. These observations suggest investigating batched/
off-thread graph updates and bounded decoded-audio residency before relying
on process nice priority. No priority settings or app code changed in this
investigation. macOS `renice -5 -p PID` is a temporary process-level option;
`-n` means a relative increment on this machine, not an absolute target.

### 2026-10-09 — Beat Sync for transition recording

Both deck widgets now expose BEAT SYNC. FLX4 unshifted BEAT SYNC presses on
either deck dispatch the same appended runtime `BeatSync` control; SHIFT+SYNC
still cycles the tempo-fader range. Sync matches the OTHER deck's current
effective BPM, then aligns phase once, without starting/stopping transport.
It stays inside the selected live/preparation engine. Missing/invalid grids
or ratios outside engine limits leave the target alone. IPC `deck.control`
also accepts `beat_sync` with value 1.

New recordings expand the gesture into explicit step Tempo + phase-only
TempoSync events. A transient recorder hint protects repeated syncs from
coalescing/thinning into a glide and is removed before serialization. Initial
state, native/master BPM and timeline tempo retain full double precision.
Historical tempo_sync playback remains phase-only. The set planner no longer
mistakes a phase-only sync for a reset to master BPM when estimating exit BPM.
UI tempo and MIDI pickup/ghost mirrors observe the resolved sync result.

Validation: build, all 51 ctests (50 in the full run, then the corrected
isolated jog/sync fixture and added set-planner check on targeted rerun),
isolated audio selftest and `git diff --check` pass. Coverage includes both
deck directions, UI/MIDI origins, paused/playing transport, release handling,
unsupported matches, exact recording/serialization/replay, on-screen buttons
and IPC workspace isolation. No user recipes/grids/cues/loops were edited.

Restarted on the user's explicit request; old PID 94971 exited cleanly through
IPC, new PID 59692 responds with the new beat_sync command and stopped decks.
No transition editor or recording was open at shutdown. Native accessibility
inspection timed out; app readiness and the new build were verified via IPC.

### 2026-10-09 — FLX4 guidance in portrait transition videos

The portrait exporter now keeps a vector FLX4 board visible below the stacked
waveforms. Shared tutor geometry/mappings place eight-beat countdown badges and
pulsing highlights over supported controls; NOW persists through continuous
moves. The action sequence retains recorded pad gestures, folds cue launches,
and labels unsupported actions APP. Tone play gets a falling-note piano with
lit keys and note names. Preparation and completed-handoff captions avoid empty
panels. GUI/CLI lead-in defaults are now eight beats; audio execution is unchanged.

Trial: Umbrella→Where Have You Been, original tone-play draft, rendered at
1080×1920/30fps for 42.100 seconds. Artifact and verification receipt are under
`/Users/fish/Music/Gravitino/Recordings/FLX4 video trial 2026-10-09/`, with final
file `umbrella-where-have-you-been-flx4-v2.mp4`. Encoded opening, physical NOW,
active piano and handoff frames reviewed. AAC stream is byte-identical to the
pre-change-layout reference rendered with identical playback options. Decode
peak 0.84557, no nonfinite/above-full-scale samples; source recipe SHA-256 stayed
unchanged. This is technical audio verification, not a listening review.

Validation: full build, 51/51 ctests, isolated audio selftest and
`git diff --check` pass. Main DJ process was not restarted. No publication.
Opened the final v2 file in QuickTime Player and verified its file URL,
42-second duration and paused 00:00 position for the user's review.

### 2026-10-09 — Gangnam Style continuation suggestions

IPC inspection confirmed Baby→Gangnam Style carries gvfp1 only while the newer
Gangnam Style→Low includes both that same gvfp1 and a structural fingerprint.
The planner compared only each endpoint's preferred identity key, so it failed
to rank the newer recipe as a continuation. `transitionGraphEndpointsMatch`
now compares the full identity-alias sets, reusing graph identity rules without
title-only matching for endpoints carrying distinct recording evidence.

Successful add-by-double-click/drag also clears the previous search, deselects
the old available item and scrolls to the next-song suggestions. This prevents
a search for Baby from hiding Gangnam Style→* after adding Baby→Gangnam Style.
Regression: the actual planner test failed with mixed old/new fingerprints
before the fix, then passed; graph checks cover symmetric matching and distinct
same-title arrangements. No user recipes, song grids or audio were edited.
Validation: full build, 51/51 ctests, isolated audio selftest and
`git diff --check` pass. The existing process (PID 94971) was left playing;
no restart preference reply arrived. The built fix takes effect on the next
restart. A read-only IPC diagnostic capture is at
`/var/folders/fg/tzdr32qd4nn2m8ft_n5zvpxw0000gn/T/gravitino-suggestions-7l7te_5b/diagnostics.json`.

### 2026-10-09 — Local IPC for app control and playback diagnostics

Added a same-user Unix socket at `~/.gravitino/ipc/control.sock` and the
standard-library client `tools/gravitinoctl.py`. Start with `ping`, `help`,
`state`, `queue.get`, or `diagnostics.save`. See `docs/IPC.md` for the full
protocol and commands. `GRAVITINO_IPC_SOCKET` overrides the path; `--no-ipc`
disables startup. Framing, byte/client/time limits, private-directory checks,
active listener protection and stale-socket recovery live in `src/ipc`.

AppControl can save/load/reorder the actual planner, control live playback and
both deck workspaces, inspect library/grids/recipes read-only, collect diagnostic
reports, and quit with explicit active-playback/recording flags. It reuses the
existing planner/live protections and ControlBus. MainWindow owns its lifetime;
IPC work stays on the GUI thread. No audio callback locks or allocations added.
No musical recipe/grid/cue/loop mutations are exposed.

The last 1,000 timestamped events retain live decode/trigger/transition/fade and
takeover decisions plus human controls. Fade decisions include actual song
identities, queued recipe, positions, entry state and reason; this enables
investigation of the earlier unexpected fade report, which is still unconfirmed.
History is in-memory since startup; capture a report before changing state or
restarting. User explicitly waived saving the current live set for this restart.

Validation: full build, all 51 tests (50 in the full run plus the corrected
synthetic fade fixture on its targeted rerun), isolated audio selftest and
`git diff --check` pass. Restarted without saving/restoring the current queue.
Verified IPC against the native app: ping, both workspaces, empty planner,
226 saved transitions / 309 library tracks, a diagnostic report written and
read back, and graceful IPC quit followed by relaunch. The socket directory and
socket both have owner-only permissions. Future routine control can use IPC.

### 2026-10-09 — Show runtime fade decisions in the planner

The Party Rock → I Love It → Old Town Road pair plans without a fade for all
original/beat-matched combinations. A read-only replay through LiveSetSession
using the user's beat-matched audio/recipes also chained normally (I Love It
handoff at ~19.07s; next entry at 96.57s). The user's reported fallback has not
been reproduced; asked whether I Love It restarted or faded directly into Old
Town Road. Do not attribute the report to recipe incompatibility.

Found and fixed a separate display mismatch: live playback could decide to
restart after a passed entry or queue change, while the planner retained only
static red lines. LiveSetSession now exposes planned/performed live boundaries;
SetRenderWindow refreshes the line and explanation on live entry changes and
retains performed boundaries after the restart is consumed. A synthetic late
append test verifies the actual red pixels, tooltip, persistence after playback
and replanning, and cleanup when leaving the session. Live/planner tests pass.
Full build, 49/49 ctests, isolated audio selftest and `git diff --check` passed.
Saved the current 18-transition queue to
`tmp/live-queue-runtime-fade-20261009.set.json`, restarted the final app and
verified the restored native planner shows 18 transitions / 21 songs / 57:05.
The exact reported playback fallback remains unconfirmed pending the user's
restart-versus-direct-fade clarification; the confirmed marker mismatch is fixed.

### 2026-10-09 — Automatic entry after a separated fade join

Fixed a stale `restartBefore` instruction in LiveSetSession: after fading out
the previous song and loading the next outgoing song, the coordinator remained
in FadeTail, never armed its transition, and could repeatedly reload that song.
Deck pause/mixer takeover happened to re-arm the entry, masking the failure.
Successful restart loads now consume the fade join before selecting Solo; edits
to later queue entries retain that consumed state for an unchanged current entry.

The regression reproduced the failure before the fix and now passes without
manual pause, seek or fader input. It covers disconnected songs, passed entries,
insufficient tempo-ramp space, starting from an incoming song, and replanning
after a fade; subsequent transitions must each fire once and the set must end.
Validation: full build, all 49 ctests and isolated audio `--selftest` passed;
`git diff --check` is clean. The user closed the old app; the fixed app reopened
successfully and its native main window was verified. The user's 18-transition
play order was visible before closing, but the backup save dialog was interrupted
before completion. Asked whether the user saved a copy elsewhere; do not restore
the older four-transition backup over a newly created plan.

### 2026-10-08 — Live transition crossing and waveform guidance

Selecting X→Y now ranks Y→* first, then *→Y, then unrelated transitions.
Live deck overview/detail waveforms share the preparation panel's human-action
and annotation projection, with orange entry markers and an entry beat/countdown
or transition-progress header. Queue/track changes refresh those markers.

Entry launch now uses an audio-render forward-crossing latch rather than a
position >= anchor check. Manual mixer/transport takeover retains a compatible
queued entry, so rewinding before it and playing across it retriggers the
transition and resumes automatic advancement. Seeking beyond it alone does not
fire or freeze the song. Explicit track replacement cancels the pending entry
and decode, preserving the DJ's newly loaded song. Tests cover overshoot,
high-tempo crossing, rewind/retry, replacement, suggestion group ordering, and
the live overview/detail marker wiring with preparation state retained.

Validation: full build, 49/49 ctests and isolated audio `--selftest` passed.
Final replacement-cancellation rerun passed live-set, planner and UI suites.
The old app closed cleanly and the final binary relaunched. On October 9,
verified the updated process and responsive native UI after the Music-library
permission prompt cleared. The user already has a new six-transition play order
open; preserved it rather than restoring the older four-transition backup at
`tmp/live-queue-crossing-update-20261008.set.json`.

### 2026-10-08 — Dynamic live set planner and independent decks

LiveSetSession now renders its own controllable two-deck graph instead of a
prerendered ring. Main deck selector switches live/preparation workspaces,
including MIDI/pads/pickup, without replacing either pair's state. Musical
live controls and track loading hand playback to the DJ; the planner can start
from either song of an entry or directly at its transition. Current live
song(s) are shown in the main view.

Upcoming entries apply immediately after validation; completed/in-flight
transitions stay protected during automatic playback. Suggestions for X→Y
rank Y→*. Internal row dragging uses mouse gestures and an insertion marker.
Replacement is available from the row context menu. Compact song rows use faint
red boundaries for sequential fade joins. Missing required stems highlight
songs and reveal preparation; skipped earlier stems do not prevent later starts.
Headphones remain optional, with an independently selected preparation output.

Validation: full build succeeded. All 49 ctests passed across the full run and
targeted reruns: the preview timing test passed alone after a parallel-load
failure; preparation-overlay targeting was corrected and the layout suite
passed. Final layout and planner/context-menu checks passed after the last UI
fixes. Isolated `--selftest` passed (15-second render, peak 0.750, no NaNs;
recorder, loop and stem checks passed). `git diff --check` is clean.
The app was restarted with the final binary and the saved Harlem Shake →
Can't Hold Us play order restored. Native UI verified the compact queue,
forward suggestions and full preparation controls at the smaller window size.
No physical FLX4 or multi-hour performance test was run. Source recipes, grids
and permanent cues are not changed by these features.

### 2026-10-08 — Editor cached stems and tone mix visibility

Transition editing automatically requests decode of already cached required
stems; missing caches still use explicit Prepare Stems. Tone Play has a volume
fader backed by the existing saved gain, with undo. The transition timeline
shows a third lane for enabled tone phrases, with pitched note clips and a
separate background-hold row; its level follows tone gain.

### 2026-10-03 — Centered, full-frame portrait-video layout

Removed the top branding/duplicate title and bottom explanatory footer. The
portrait painter now uses equal 32-pixel side margins, larger stacked waveforms,
larger action prompts and full-height, equal-width deck cards (or a tone roll).
Platters, EQ dials, faders and stem readouts grow with the available space. All
export resolutions retain the same centered composition. Audio/scheduling and
source transitions, grids, cues and loops are untouched. Existing MP4s and the
published TikTok remain unchanged; the revised trial is a separate export.

Verification: full build, all 49 ctests and isolated `--selftest` pass. New
raster checks protect centering/coverage at 360/720/1080 widths, duplicate-title
removal and tone/mixer switching. Mixer/tone frames and the actual export at
8/46 seconds inspected; QA: `/tmp/gravitino-video-layout.u1VFuG`.
Updated trial: `Recordings/boombayah-to-mans-not-hot-portrait-centered-20261003.mp4`,
1080×1920/30 fps, 58.100 s, 25,442,002 bytes. Its AAC stream is byte-identical
to the original (SHA-256 `4bd493b4988be4831c072d7ddf5368e04ba55b400ef585ebdbfc2326fa264311`).
Original video and transition hashes verified unchanged. No app restart,
publication, commit or push performed for this layout patch.

### 2026-10-03 — Portrait transition-video export

New right-click **Export portrait video…** action in the transition library,
plus standalone `--export-video` settings GUI and `--render-transition-video`
CLI. Produces a 9:16 H.264/AAC MP4 through FFmpeg with sample-clocked private
Perform audio, actual scrolling deck waveforms, beat/BPM readouts, action/next
prompts, EQ/faders/stems/FX and rotating platters. Optional tone-roll view uses
authored notes. Defaults: 1080×1920 at 30 fps, key lock, 4-beat lead/8-beat tail.
Export is cancellable, refuses overwrites, verifies source identity/saved grids
and requires prepared stems. No source recipe, cache, grid, cue or live audio
mutation. `decodeSetAsset`/`decodeSetStems` expose the existing read-only set
decoders; no new analyzer or scheduler was introduced.

Verification: full build, all 49 ctests and isolated `--selftest` pass. Synthetic
tests compare encoded AAC against shared-player PCM, protect source bytes,
check loop/pre-roll/tail behavior, typed UI defaults, drawing, capabilities,
missing stems, identity changes, source edits, cancellation and no-overwrite.
Compact settings dialog plus actual frames at 8/46 seconds inspected.
QA directory: `/tmp/gravitino-video-qa.QHfmhq`.

Trial: `Recordings/boombayah-to-mans-not-hot-portrait-20261003.mp4`, 58.100 s,
1080×1920/30 fps H.264 + AAC, 11,988,499 bytes. Audio/video durations agree;
decoded audio peak -1.3 dBFS. Recipe SHA-256 remains
`197689d4ece4aadcc8b6e1372d41a9e138f02199f8615e5c2d49d4d07b0c94d9`.
No user-data edits, app restart, commit or push. Menu appears on next launch;
the standalone export dialog can run alongside an older live app without
claiming its audio device.

### 2026-10-03 — Safe neutral ceiling for editor EQ controls

Transition editor LOW/MID/HIGH lanes, performance-strip sliders and inspector
arrow/wheel steps now top out at 0.5 (neutral). Explicit numeric entry still
accepts 0–1, including partial boosts. Converting a fader/stem/button to EQ
defaults to at most neutral instead of carrying a full-scale value into gain.
Existing boosts remain visible on expanded lanes and survive selection,
Undo/Redo and horizontal timing drags; live mixer controls are not affected.
Lane reference lines and inspector help explain neutral versus boost.
No playback/schema, user transition, grid, hot-cue or saved-loop changes.

Regression coverage exercises all three EQ bands on both roles, top-edge point
creation/dragging (including lanes with existing boosts), typed 1.0/0.75,
arrows/wheel, type conversion, fixed/assignable sliders, unaffected non-EQ
ranges and unchanged source bytes. Full build, all 48 ctests and isolated
`--selftest` pass. Compact 1100×760 editor rendering checked with synthetic
data; QA artifacts: `/tmp/gravitino-eq-qa.86XlDn`. No app restart, commit or push.

### 2026-10-02 — Smooth mouse jog and independent editor preview audio

Mouse fine jog no longer changes running PCM position abruptly. Untouched
PlatterScratch packets accumulate a distance correction; an audio-owned 20 ms
smoother temporarily bends speed (±25% maximum), retaining 0.2 ms/pixel, reversal,
Key Lock, playing/paused intent and loop safety. Paused positioning and physical
touch-gated vinyl scratching remain separate. Stops/seeks/reloads clear stale
corrections. No schema, transition recipe, permanent cue or grid changes.

`TransitionPreview` moves the entire private engine/player lifetime and rendering
to a dedicated producer, independent of GUI timers/library pools. Shared player
semantics and immutable captured playback context remain; render blocks split at
authored events/end/cursor. Callback only drains the lock-free PCM/timestamp ring
(64 ms target), reports underruns, and never takes the command mutex. GUI updates
at 30 Hz, waveform bands are cached in bounded tiles, summaries are cached, and
programmatic row selection no longer repopulates the inspector twice. Player
side-tables are thread-local so simultaneous live/private players cannot race.
Live Perform/Tutorial still use their existing GUI scheduler; a wider live
sample-accurate scheduler migration is not included in this editor stability fix.

Verification: full build, all 48 ctests (including native accessibility) and
isolated `--selftest` pass. Synthetic click/distance tests cover Key Lock on/off,
reversal, seeks, reloads and loops. The new preview test withholds GUI event
processing for 1.1 seconds while the callback consumes audio: zero underruns and
sample-identical output to the same player/DSP render, including tempo/loop/FX
events. Existing editor MASTER-ring tone/ordinary parity and C/Space/stop tests
pass. Compact editor screenshots checked under `/tmp/gravitino-audio-qa.7n2x4h`.
App was closed on entry; launched the rebuilt binary and verified its visible
Gravitino DJ window (PID 79020). No user-data edits, commit or push performed.

### 2026-09-26 — Umbrella → Where Have You Been tone-play draft

User supplied the local Maoni mashup and identified 1:25 as the relevant start.
Analyzed the original phrase and isolated reference vocal: original Umbrella at
~90 BPM, B-flat repeats, tempo rise to 128, E-flat/D/C riff, incoming vocal entry.
Created only `Transitions/umbrella-to-where-have-you-been-tone-play-draft.transition`
(`bfb9a3b8-56fe-4251-a911-acf23f1e21cf`), 15 editable notes with small note tails,
tempo/stem automation and teaching labels. Existing 120 transition files were
hash-checked unchanged; no song grid, permanent cue or source audio edits.
Prepared missing stems for both original songs into their new fingerprint cache
directories. Temporary reference stems remain under the QA directory, never
used as playback assets. The portable recipe references only the user's two
original songs. The extra produced bass layer in the reference is NOT recreated;
intermediate pitch-rise notes use nearest piano semitones. This is explicitly an
editable first draft, not a claim of a bit-identical recreation.

Added `tone_play.source_stem: vocals` and `tone-play-stem-source.v1` capability,
defaulting to unchanged full-mix sampling. GUI Vocals only checkbox is undoable;
slice/key/whole-mix previews use the selected source. Missing/incomplete vocal
stems fail closed and all desktop/export/phone preparation paths require them.
Old recipes serialize/play unchanged. Full source waveform remains the navigation
view, documented in the checkbox tooltip. Tests cover PCM equivalence to an
isolated vocal source, unchanged default audio, validation/capabilities, GUI Undo
and mobile/desktop parity with the vocal source enabled.

QA: `/tmp/gravitino-umbrella-tone.8GE6HR`. Exact local vocal alignment correlates
.9866; source is Umbrella 98.49–98.94 s (canonical 141.059523–141.711936), root B-flat3.
Outgoing anchor ~125.999727; incoming anchor ~93.076545. Shared-engine preview is
35.669 s, finite, peak .857657; note trigger deviations from authored reference
positions ≤2.82 ms; measured note pitches are within .12 semitone of targets.
Preview: `Recordings/umbrella-to-where-have-you-been-tone-play-draft-20260926.mp3`.
Use KEY LOCK ON for the original lead-in, as noted in the recipe/cue labels;
key lock remains user playback context, not serialized transition setup.
Full build, all 47 ctests, isolated selftest, compact editor screenshot, mobile
core and signed physical-iPhone builds pass. Mac app remains open pending safe-close confirmation; no restart,
device installation, commit or push performed for this task yet.

### 2026-09-26 — Continue the sung vowel instead of introducing a new held note

User heard a jarring new sound after “minor.” Draft 5's previous hold started a
full-mix periodic loop three semitones below the original isolated vocal. Added
opt-in `sustain.continue_vocal_from_beat` / `tone-play-vocal-continuation.v1`:
copy a prepared vocal-stem intro from an explicit source frame, play forwards
at native pitch, then join the crossfaded vowel loop without a phase restart.
The foreground sampler, pitches and gates are unchanged. Missing stems refuse
preparation; desktop/editor/export/mobile stem requirements all include this
mode. BACKGROUND HOLD exposes Continue live vowel / From song beat, locks Start
note to root, and uses normal validation/Undo and isolated hold audition.

Only draft 5 revised in place. Exact prior file is backed up at
`~/.gravitino/backups/draft5-continuous-nor.kdtVRG/draft-5-before.transition`.
Continuation starts at transition 11.60 / source 114; the original vocal fades
down over the same 180 ms as the held voice fades up. Native pitch waits two
beats, rises one semitone at 13.60–21.60, waits two more, then the unchanged 160
short notes begin at 23.60. This deliberately replaces the artificial initial
three-semitone drop with a smaller rise from the actual vocal pitch. Loop joins
were reselected inside the same source slice for the isolated stem (~.987
overlap correlation). Gasolina launch 39.437693 and all incoming events,
anchors, initial states, permanent cues and grids are untouched. All other
transition-library files were hash-checked unchanged.

Shared-engine render: 59.068 s, finite, peak .7600, validated exact handoff;
preview `Recordings/not-like-us-to-gasolina-draft-5-continuous-nor-20260926.mp3`.
QA `/tmp/gravitino-continuous-nor.QoTTMS`. Full build, 47/47 ctests, isolated
selftest, compact editor screenshot and signed iPhone build pass. Tests cover
source-frame continuity, first/subsequent wraps, late entry, block invariance,
missing stems, native-pitch validation, unchanged short notes, capability/round
trip, GUI/Undo and phone/desktop PCM parity including packaged vocal stems.
User saved and closed the Mac app for the update; reopened the rebuilt app and
verified its Gravitino DJ window. No phone install or git push.

### 2026-09-26 — Draft 5 wait / rise / wait revision

User requested two beats at the starting pitch before the rise and two at the
target before the rapid notes. Added optional `pitch_glide.delay_beats` (default
0, omitted at zero); positive values require `tone-play-glide-delay.v1` so earlier
glide players cannot start moving too soon. DSP preserves phase during the wait,
glide and target hold. Editor exposes Wait before; its guide shows all three
segments and isolated hold preview includes both the wait and target plateau.

Revises only draft 5 in place, retaining its UUID and backing up the previous
version at `/Users/fish/.gravitino/backups/draft5-wait-rise-wait.lPVKGo/draft-5-before.transition`.
Held note begins at 11.92; wait until 13.92, retain the same 7.68-beat rise until
21.60, then wait until rapid notes begin at 23.60. Notes/incoming events shift
+4 beats together; full Gasolina starts 39.437693. All source/vowel bounds,
foreground note sounds, outgoing echo/stem controls, grids and cues are unchanged.
Preview: `Recordings/not-like-us-to-gasolina-draft-5-wait-rise-wait-20260926.mp3`.
Actual-engine render: 59.068 s, peak .7600, finite audio, validated handoff.
Full build, all 47 ctests, isolated selftest and compact editor screenshot pass;
the signed iPhone build also succeeds. Verified all 119 other recipes unchanged.
No app restart or device install performed.

### 2026-09-26 — Draft 5 held-vowel pitch rise

Added optional typed `sustain.pitch_glide` and `tone-play-glide.v1`: continuous
semitone-linear pitch change from the hold's starting sampler key to a target
over a specified beat duration, then constant target pitch. Phase is continuous;
foreground notes, deck transport/grids and the no-glide audio path are unchanged.
BACKGROUND HOLD exposes Glide pitch / To note / Over beats and a purple pitch
guide; isolated Preview hold includes the full glide. Safe validation, unknown
fields, capability refusal, Undo, tempo/loop/stop behavior, block invariance,
frequency trajectory, desktop preview/Perform and phone PCM parity are tested.

Created only `draft 5.transition` with a fresh UUID from the existing draft 4.
The opening is eight beats from original nor to first short note (four longer).
Hold remains at transition beat 11.92, starts at sampler key 57 and reaches 60
over 7.68 beats, exactly at the first hit at 19.60. Hold length extends by four;
all 160 notes and all incoming events shift +4 together (Gasolina Play 35.437693).
Slice/vowel region, short gates/pitches/velocities, outgoing stem/echo automation,
anchors, cues, grids and initial setup are unchanged. Existing 119 recipes were
hash-checked unchanged before publishing the new file. New longer/rising version
was authorized; that permission does not extend to older drafts or other recipes.

Full build, 47 ctests, isolated selftest and compact editor screenshots pass.
Shared-engine 56.692 s render is finite, peak .7600; MP3 at
`Recordings/not-like-us-to-gasolina-draft-5-pitch-rise-20260926.mp3`.
QA/source snapshot: `/tmp/gravitino-draft5.oqD1nZ`. Signed physical-iPhone build
also succeeds, but the phone was unavailable, so the new capability is not yet
installed there. Existing phone builds explicitly refuse this new glide recipe.
Mac app left running pending the user's safe-restart response. No commit/push.

### 2026-09-25 — Gravitino Pocket development build

Native portrait iOS app and desktop right-click **Send to phone · QR…** action.
The phone links the existing C++ playback engine, importing unchanged recipe/audio,
exact saved grids and required prepared stems; no second transition interpreter
or automatic analysis. Fine diagonal jog remains 0.2 ms/point; the lower panel
can show read-only tone notes. Private iroh share sessions expire after 20 minutes
or close with their dialog; imported packages remain offline. Bulk/set playback
is deferred. Build details, memory/security limits and license/distribution
follow-ups are in `mobile/README.md`. No user transition/cue/grid writes.

Verification: installed and launched on the user's physical iPhone 12; no
simulator used. Imported a copied draft 4 (Not Like Us → Gasolina), both original
MP3s and required prepared stems over iroh using the QR invite's URL. Closed the
sender and tested offline playback to authored beat 61.0284459: completed,
160 tone notes decoded, pause held the clock, zero buffer underruns. Checked
real-phone screenshots of both wheels and the tone view. A final partial audio
callback is intentionally silent after the authored end, not an underrun.
All 47 desktop tests and isolated `--selftest` pass; 3 Swift transfer tests pass;
synthetic mobile/desktop PCM comparison has zero sample error. Mac app reopened
with the new QR context-menu action. Camera scanning, iOS screen-recorded audio
and arbitrary WAN conditions remain hands-on checks; this is a development-signed
build, not an App Store release. No user files modified; no commit/push requested.

- 2026-09-25 (codex): **Unfiled smart library view.** The sidebar now always
  shows Unfiled with a live count of audio files directly under the scan root,
  not its descendants or outside-root imports. It includes queued songs, works
  with search/recommendations/sorting, stays selected through moves/rescans, and
  does not create an Unfiled directory. Regression tests cover empty state,
  newly added songs, moves, changed roots and distinction from Undone/real folders.
  Full build, 46/46 tests (including native accessibility), isolated audio
  selftest and compact screenshot pass. After the user confirmed a safe app
  closure, moved all 179 root songs to ~/Music/acacia through the tested folder
  backend, holding the GUI lock and performing no audio analysis. Verified
  identical audio/timestamps, all 179 grids/cues/loops/unknown setup fields,
  catalog song IDs/offsets/bindings, and byte-identical 119 transition recipes.
  Unfiled now has zero songs; other folders were untouched. All four saved set
  plans validate after relocation and required no edits. Exact original audio,
  caches, catalog, recipes and a verified manifest are backed up at
  ~/.gravitino/backups/acacia-20260925.qrcfky. Read its README before recovery.
  Use Qt/NFC paths for cache keys: other macOS runtimes can list decomposed
  Unicode names and appear to miss existing setup. No automatic regridding or
  recipe modification is justified by organizing folders.
  Reopened the updated app after verification. Native library UI reports
  acacia (179) and Unfiled (0).

- 2026-09-25 (codex): **Library folder organization.** Added a New folder button,
  nested/empty real folders, right-click Rename/Move/Open in Finder, and bulk
  song selection with Move songs. The scan root is explicit, so a library with
  all songs in one folder does not lose that folder from the sidebar. Moves
  preserve effective grids, hot cues, saved loops, catalog identities/offsets
  and transition bindings without touching recipes or audio tags. Exact setup
  and catalog recovery snapshots live in cache/library-moves; stale/corrupt
  setup, collisions, symlinks, cross-volume movement and active analysis fail
  closed. Playback/editor/recording/stem/live/export guards prevent moving files
  in use. Queued analysis, pending loads, stopped deck objects and in-memory set
  asset choices follow new paths. External playlists/saved set plans are not
  rewritten (the UI warns). Regression coverage uses disposable fixtures only;
  no real user songs, grids, cues, loops or transitions were reorganized here.
  Full build, all 46 ctests (including native macOS accessibility), and isolated
  audio selftest pass. A real PCM file was moved then reopened through the
  production analyzer with unchanged corrected grid, cues, loops and confirmed
  endpoint binding. Compact-window screenshot checked at
  /tmp/gravitino-folder-qa.rtuuov/folders.png. Existing live app left running;
  no restart performed without the user's confirmation.

- 2026-09-25 (codex): **Library search / transition-status starvation fix.**
  A sample of the hung live process during “le gayi” search showed the GUI
  repeatedly running endpoint fingerprint comparisons from Status `data()`:
  each analysis progress signal invalidated every transition and the shared
  search also filtered the hidden transition table. Status now reads cached
  text only; matching is deduplicated and drained in short yielding batches,
  progress reuses matches, and status notifications are coalesced and scoped.
  A separate descriptive search role excludes transient status. Profile,
  binding, import, reset and recipe-reload invalidation preserve fresh matching
  semantics; playback still revalidates decoded audio independently. Added
  120-transition/500-asset cache tests and a 120-transition structural-fingerprint
  UI fixture exercising repeated search, paints, progress storms, binding
  changes, analysis errors/retry/readiness and rescans. Full build, all 45
  ctests (including native accessibility) and isolated audio selftest pass.
  Restarted the app after a normal quit and repeated “le gayi” in the real
  library during analysis: UI responds and the former status-matching stack
  no longer monopolizes the main thread. QA: /tmp/gravitino-search-fix-qa.c3WCf8.
  All 116 saved .transition/.gvt files verified byte-for-byte unchanged.
  No transition recipes, song grids, permanent cues, cache schema or matching
  thresholds changed. Do not “fix” UI freezes by clearing user analysis caches.

- 2026-09-25 (codex): **Protected live queue / request preparation, first release.**
  Software checkpoint 8761b9d and recipe backup c78d2c9 pushed before feature work.
  SetRecorder now also starts an isolated streamed set, using the shared set
  renderer/player and BPM/EQ bridging. Dedicated producer + bounded 30-second
  ring; queued mix alone reaches MASTER, main decks and editor reach FLX4 phones.
  Pause/stop/end/error retain isolation until explicit safe return. Controller
  PLAY/CUE lights alternate throughout protection; physical volume controls are
  explicitly excluded. Append-only candidate queues validate on safe boundaries,
  reject changed accepted snapshots and already-buffered entrances. File → Add
  request audio inserts prioritized analysis rows without a library reset.
  No transition schema, source recipe, grid or permanent hot-cue mutation.
  Full build, 45/45 ctests, isolated audio selftest and the 1100×700 queue-window
  check pass. Follow-up tests cover enabled live controls and safe shutdown;
  physical FLX4 output/LED audition remains unverified. QA snapshot/selftest:
  /tmp/gravitino-live-final.sdL4Vg. All 88 backed-up .transition files still
  match the saved library byte-for-byte; no app restart performed.
  See docs/LIVE_QUEUE.md for workflow, buffering limitations and hardware QA.

- 2026-09-25 (codex): **Transition-pair analysis priority and Status.**
  Cached catalog profiles let transition selection find both endpoints before
  background decoding finishes. Both are promoted to the interactive queue;
  the owned pending pair loads only after fresh matching of both decoded assets.
  Intervening deck changes/playback, selections, rescans and preview leases
  cancel unsafe pending loads. Transition Status shows both endpoint progress
  and errors, or Ready (2/2 songs). Does not alter grids, cues or recipes.
  Regression coverage verifies both urgent jobs, no half-loaded pair, fresh
  validation and readiness updates alongside the existing deferred-load tests.

- 2026-09-25 (codex): **Separate draft 4 with user-specified stem stages.**
  Created draft 4.transition with a new UUID from the user's latest edited
  draft 3 (634f38aa…). Anchor is canonical Not Like Us beat 102.40: bass/drums
  off at +0, melody off at +4 (106.40), half-beat vocal echo at +8 (110.40).
  Retained the user's echo-wetness ramp, late FX-off and long fader fade;
  shifted the remaining schedule +7.6 beats to preserve original song-relative
  timing. Nor slice, hold, all 160 notes, pitches/gates/velocities and Gasolina
  alignment unchanged. Private engine render asserts each staged stem/FX state,
  incoming launch, post-stop sampler clock and final handoff. Peak .7600;
  54.316 s MP3: Recordings/not-like-us-to-gasolina-draft-4-staged-exit-20260925.mp3.
  QA/source snapshot: /tmp/gravitino-draft4.H5cH4F. No software, existing recipe,
  grid or hot-cue edits; no restart. Library discovers draft 4 automatically.

- 2026-09-25 (codex): **Draft 3 earlier vocal-echo entrance (recipe only).**
  User disliked the abrupt full-mix opening sampler hit. Authorized revision
  starts four beats earlier at canonical outgoing beat 110, fades instrumental
  stems out over one beat, then enables half-beat echo on vocals only. Removed
  the opening sampler retrigger; original vocal fades/stops at +4.48 while the
  echo rings into a gentler 180 ms hold attack. Fader fades by +8, before rapid
  tones; FX/stems restored while stopped. Four-beat nor opening remains; rapid
  passes now start at +8/+24, Gasolina PLAY +23.837692984435865. The 160 rapid
  notes, slice, pitch/gates/velocity, effects and relative incoming timing are
  unchanged. Prepared outgoing stems are required; cached stems were used for
  a real-engine render with stem isolation, echo/tail, stopped-dry, sampler-clock
  and handoff assertions. Five targeted tests pass. No application code/grid/
  permanent cue changes or restart. Previous recipe backed up under
  ~/.gravitino/backups/draft3-vocal-echo.usb5jc; QA in
  /tmp/gravitino-vocal-echo.xeTLCT. Updated 54.316 s WAV/MP3:
  Recordings/not-like-us-to-gasolina-draft-3-vocal-echo-20260925.{wav,mp3}.

- 2026-09-25 (codex): **Live transition-file refresh and approved draft 3 hold.**
  Store file/directory watching + metadata fallback/hash caching handle external
  edits, atomic replacement, rename/delete and invalid-file repair. Model reset
  begins before store replacement; panel owns recipe snapshots and defers updates
  until finish/abort. Clean idle editors reload while retaining their cursor;
  unsaved/staged edits and audition are preserved, with explicit Reload Saved and
  existing conflict-safe saving. Source files are never written by reload.
  Fractional canonical offsets now phase editor beat grids correctly; fixed
  negative local beats receiving erroneous downbeat emphasis in detail waveform.
  User saved/closed Gravitino and explicitly authorized Not Like Us downbeat at
  canonical 10.40: effective firstBeatSec 7.1917696288176325, catalog offset 10.4,
  BPM unchanged. All canonical timestamps, permanent cues/loops, detector evidence
  and other song grids preserved. Original bytes backed up at
  ~/.gravitino/backups/draft3-hold-grid.MPeN7d; QA in
  /tmp/gravitino-live-reload.C1RyYo. Draft 3 retains slice 114–114.5 and note pitches:
  original syllable once through the existing quiet echo/reverb, exposed vowel
  hold for four beats, rapid tone passes at 4 and 20, no drums-only lead-in.
  Gasolina PLAY at 19.837692984435865 includes measured key-lock attack latency
  at the authored BPM. Separate actual-engine renders reduced repeating attack
  phase difference from ~37 ms to <1 ms (individual leading-edge median ~2.5 ms;
  vocals/weaker attacks have larger detection uncertainty, not a perfect guarantee).
  The 34-beat song lead-in remains in the share preview. No format-schema change.
  Full build, all 44 ctests, isolated selftest and compact editor capture pass.
  Integrity comparison of 565 existing cache/transition files changed only the
  approved draft 3 and Not Like Us cache; catalog semantic diff is restricted to
  that asset's anchor/offset. Export: Recordings/not-like-us-to-gasolina-draft-3-
  four-beat-hold-20260925.{wav,mp3}, 54.316 s. Other drafts/hot cues untouched.

- 2026-09-25 (codex): **User rejected draft 3's drums-only lead-in.**
  Restored the pre-drums full Gasolina entrance exactly: transition beat 16,
  source beat 0, all stems at unity, no stem-restore events at beat 32. Kept the
  revised 160 notes, effect tails and background hold/duck unchanged. No app-code
  changes or restart in this turn. Backup of the drums version:
  ~/.gravitino/backups/draft3-no-drum-leadin.QBqu4b/draft 3.before.transition.
  Recipe-only QA/preview: /tmp/gravitino-tone-no-drums.VRQvNU. This supersedes
  the drums arrangement described in the previous entry; it is a restoration
  of the requested entrance, not another attack-alignment adjustment.

- 2026-09-25 (codex): **Short-note tails and corrected draft 3 rhythm.**
  Added optional `TonePlayEffects`/`tone-play-effects.v1`: independent quiet
  echo/reverb returns preserve the dry sample, bounded tails extend validation,
  and optional smoothed hold ducking lowers only the sustained background under
  short hits. Editor SHORT-NOTE TAILS exposes all settings with Undo and audition;
  preview/Perform/export share the sampler, with FX allocated/initialized off
  the callback. Unknown fields survive and absent/disabled effects preserve old
  audio. Tests cover dry C-sharp preservation, tails, tempo, block invariance,
  background isolation/ducking, capabilities/limits, real editor-ring parity,
  UI/Undo and WAV export. Full build, all 44 ctests, selftest and compact editor
  captures pass. A new test initially held a dangling QJsonValueRef; fixed it to
  own a QJsonValue, then reran the entire suite successfully.
  With explicit user approval, revised only draft 3: two exactly 16-beat passes
  of the measured Gasolina attack pattern (160 short notes), drums-only at 16,
  full incoming stems at 32, quiet tails and 90% foreground-triggered hold duck.
  Original slice/root/short gate and C/C-sharp pitch contour stay intact. Incoming
  recipe source offset aligns its drum build; neither song's grid was changed.
  Prior check measured deck-clock phase only, NOT musical attack accuracy. Do
  not mistake it for onset validation again: this audit used the melodic stem's
  smoothed leading edges and repeating two-beat rhythm (not loudness peaks).
  Exact pre-edit backup: ~/.gravitino/backups/draft3-refine.UxWYiA.
  QA scripts/candidate/actual-engine WAV and captures:
  /tmp/gravitino-tone-refine.k8Y4CI. Render peak .7564; 32.038 s audition, with
  explicit no-opening-loop/drums-only/full-stem-restoration assertions.
  Post-save hashes verify all other 549 transition/cache files are byte-identical;
  only the authorized draft 3 differs. Existing unrelated dirty work
  and tmp/ are preserved. No commit/push requested. Running app still needs
  the new build; restart approval was requested, not assumed.

- 2026-09-25 (codex): **Independent sustained vowel beneath tone-play hits.**
  Added optional typed `tone_play.sustain` and `tone-play-sustain.v1`, retaining
  unknown fields and refusing missing capabilities. Existing one-shot notes are
  unchanged. One dedicated background voice loops a pre-crossfaded vowel region
  inside the original slice with independent beat/length, pitch, level and
  attack/release; it never loops deck transport or stacks retriggers. Preview,
  Perform and export share the allocation-free sampler path. Editor has a
  BACKGROUND HOLD panel, purple source-region selection and timeline band,
  isolated Preview hold and ordinary combined Preview mix. Slice/key audition
  explicitly excludes the background. Edits are undoable and preserve the
  foreground pattern. Compact windows scroll the sampler workspace instead of
  compressing fields into the piano roll. Full build, all 44 ctests, isolated
  selftest and 1280×820 top/bottom editor captures pass. Tests cover independent
  layer summation, long holds, smooth boundaries, callback-block invariance,
  tempo/loop/stop continuity, capability/unknown-field round trips, source-region
  drag/Undo, isolated audition, real editor-ring parity and WAV metadata/export.
  Applied only the user-authorized draft 3: a quiet hold at beats 0.4–32 inside
  the original 114–114.5 slice, keeping all 118 short hits and handoff unchanged.
  The other 498 transition/cache files are byte-identical. Exact backup:
  ~/.gravitino/backups/draft3-sustain.nIfQRF; QA/audio artifacts:
  /tmp/gravitino-tone-sustain-qa.nsUGMS. Existing dirty work and repo tmp/ remain
  untouched; no commit/push requested. App gracefully restarted with this build
  on 2026-09-25 after user approval; draft 3's saved bytes stayed unchanged.

- 2026-09-25 (codex): **Tone slice navigation and multi-bar note editing.**
  Added separate source-waveform −/+ zoom, Fit slice, Whole song, pointer-anchored
  Command-wheel zoom, pan scrolling and a scrollbar; START/END handles, fractional
  grid labels and the duration readout make close trimming explicit. Existing
  slice opens fitted; enabling a new instrument also fits it. Piano ruler drag
  selects bars, empty-area drag selects a rectangle, Shift-click changes membership.
  Command-C/V and Copy/Paste retain the selected range's silence and note timing,
  pitch, gate, velocity and extra fields. Repeated paste advances by range length;
  grouped move/resize/delete/duplicate are undoable. Clipboard parsing is bounded
  and uses tone validation. Added 1/32 and 1/64 beat plus Off snap, removed the
  quarter-beat drawing minimum, and raised piano zoom to 1024 px/beat. The existing
  1/64-beat schema limit and playback remain unchanged. Prior CUSTOM echo patch
  remains in the worktree; no user audio, recipe, grid or permanent cue edited.
  Full build, all 44 ctests, isolated selftest and the 1280×820 themed editor
  capture pass, including anchor-preserving zoom, non-mutating pan, trim/Undo,
  forward/reverse bar selection, repeated paste, rectangle/Shift selection,
  malformed clipboard refusal and drawing/resizing short gates. Gravitino was
  gracefully restarted with this build. No commit/push requested for this patch.
  QA artifacts: /tmp/gravitino-tone-selection-qa.32Ikge.

- 2026-09-24 (codex): **CUSTOM Vocal Echo / Instrumental Echo and editor wheel axes.**
  NORMAL CUSTOM pad right-click menus now select either stem-echo action or the
  existing saved-loop/audio behavior, without clearing saved loops/cues or audio
  assignments. Hold isolates vocals or instruments and applies echo; release
  restores the prior FX and fractional stem levels. Wet/beat settings are editable.
  Missing stems refuse the action with preparation guidance. Every underlying
  FX/stem press and restoration travels through ControlBus with a pad input hint;
  the recorder preserves discrete macro steps instead of thinning/coalescing a
  quick tap or smearing restoration into a ramp. Existing transition controls and
  YAML format are unchanged. Mode/bank changes release effects; track reload
  discards stale restoration. Main timeline and tone piano roll use vertical wheel,
  Shift-horizontal and Command-zoom, preserving native trackpad axes. Synthetic
  tests exercise actual assignment menus, persisted settings, missing stems,
  recording/YAML/player round trip, prior enabled FX, cue/loop preservation,
  reload safety and both scroll axes. Full build, all 44 ctests and isolated
  selftest pass; QA output: /tmp/gravitino-stem-echo-qa.tZuwiV. No user recipe,
  audio, grid or cue data modified. App not restarted; patch not committed/pushed.

- 2026-09-24 (codex): **Tone-play sampler and piano-roll editor.** Added an
  optional typed `performance.tone_play` with required `tone-play.v1`, lossless
  extra fields, finite/range/polyphony validation and non-destructive legacy
  save refusal. Editor has a source-waveform IN/OUT selector, root/level,
  default layering (user confirmed), optional replace-outgoing, snap/draw/
  move/resize/duplicate/delete piano notes, exact note fields, Undo/Redo,
  key/snippet audition and whole-mix preview. Source song beats and note
  transition beats are explicitly distinct. Tutor is disabled with a tooltip
  and a player-side guard. Shared sample-clock audio uses a bounded 16-voice
  one-shot resampler, not an editor-only synth; Perform/PRIME/set WAVs use it
  too, with portable pattern metadata. Higher pitches shorten the snippet;
  pitch-independent note stretching is not implemented. Sample layer has its
  own gain after song DSP/fader; it does not inherit stems/FX/EQ automation.
  Existing user recipes, audio, grids and permanent cues are untouched.
  Added sampler/model/export/UI regressions and real editor/Perform audio
  parity including reversed decks. QA artifacts: /tmp/gravitino-tone-qa.CsWSP3.
  Before this feature, pushed software safety checkpoint e0f78db and the
  separate 84-file transition backup f9e6a2a; tmp/ remains excluded.
  Full build, all 44 ctests (including native Cocoa accessibility), isolated
  selftest and a themed 1280×820 editor capture pass. No real-library audition
  or app restart was performed for this feature; the user can listen in-editor.

- 2026-09-24 (codex): **Grid recovery confirmed by the user.** After an explicit
  one-time authorization and closing the app, restored Low, S&M, How We Party
  and Turn Down for What anchors in only their four local caches/catalog assets.
  No BPM, hot cues, saved loops, audio, `.transition` or `.gvt` files changed;
  all 110 transition-library file hashes were verified unchanged. Exact prior
  settings and field-level notes are in the local backup
  ~/.gravitino/backups/grid-restore-20260924.SuG6G2 (do not commit private caches).
  User listened to the suggested transitions and confirmed they are all good.
  Added a permanent data-safety checklist to CLAUDE.md so future work cannot
  mistake a timestamp refresh or beat-zero edit for disposable analysis.

- 2026-09-24 (codex): **Protect saved song setup across file/cache refreshes.**
  Fixed the pre-existing timestamp-mismatch path that re-analyzed audio and
  discarded its effective BPM/downbeat, hot cues and saved loops. Cache reuse
  now verifies local decoded identity independently of mtime; tag-only changes
  refresh metadata without regridding. The optional `gvpcm1` cache identity is
  exact and position-sensitive except for terminal digital silence/subnormal
  padding (a real Low MP3 tag edit changed 88 such frames). Playback PCM is not
  modified. Legacy caches upgrade using exact file SHA where available; changed
  legacy files without enough identity evidence remain unloaded rather than
  guessing. Analysis upgrades also retain automatic grids, since existing
  transitions may reference them. Unverifiable/replaced audio, corrupt caches,
  failed backups and concurrent/stale writes cannot overwrite the saved setup.
  Cache writes atomically archive their preceding JSON in cache/preserved;
  failures show Needs attention and a detailed load/hover explanation.
  New temporary-only regression coverage protects timestamps, WAV/MP3 tags,
  legacy upgrades, changes beyond the short fingerprint window, restored audio,
  backup failure, stale decks, leading/interior silence and analysis upgrades.
  A copy of the actual Low MP3 retains its test downbeat/cue after timestamp and
  tag edits; Gangnam/Low PCM still matches the original decoder sample-for-sample.
  Full build, all 43 ctests and isolated selftest pass. QA:
  /tmp/gravitino-grid-preservation-qa.wzLUKq. No user transition, audio, cue/grid
  cache or catalog modified; no old reference downbeat automatically restored.
  Prior dirty changes and tmp/ preserved. App not restarted; not committed/pushed.

- 2026-09-22 (codex): **Interactive analysis priority and per-song progress.**
  TrackLibrary now owns explicit pending/urgent queues instead of submitting the
  entire scan to the thread pool. Three background jobs reserve a fourth slot
  for LOAD/double-click/controller requests; pending requests are promoted and
  deduplicated, active jobs continue, errors can be retried. Generation-scoped
  cancellation and destructor joining protect rescans/shutdown. Status cells
  show queued 0% bars, weighted decoding/waveform/fingerprint/BPM/key progress,
  ready bars, and error details. Internal callbacks are throttled on delivery;
  decoding measures file reads without an expensive MP3 frame-length query.
  Unfinished songs can be requested for either stopped deck and load once ready;
  a new request replaces the old one, while playing/replaced decks, disabled UI,
  preview leases and resets cancel unsafe delayed loads. No automatic playback.
  Synthetic gated-worker/UI tests cover priority, duplicate requests, monotonic
  progress, retries, rescans, shutdown, sorting, double-click and load guards.
  Original/new decoder PCM matches exactly for WAV/FLAC/AIFF, CBR/VBR MP3,
  missing-Xing MP3 and resampling; existing cache/grid/cue tests also pass.
  Missing-Xing coverage asserts decoder parity only, not a new structural-match
  guarantee (the existing matcher scores that padded synthetic fixture lower).
  Full build, all 42 ctests, isolated selftest and themed compact library capture
  pass. QA: /tmp/gravitino-analysis-priority-qa.IrvFXG. Protected transition/cache
  hashes unchanged; all prior dirty work and tmp/ preserved. This improves access
  during analysis, not synchronous discovery or full-library memory use. App not
  restarted; changes not committed or pushed.

- 2026-09-18 (codex): **Library search accessibility crash repaired.** Reproduced
  the supplied crash at exactly `QAccessibleTable::modelChange + 220` with an
  isolated native table. The earlier Cocoa workaround protected borrowed table
  IDs but still deleted real cell interfaces from native row cleanup, leaving
  Qt's child-ID cache stale for the next search/filter removal. Cleanup now
  evicts only the matching Cocoa representation; Qt owns interface lifetime.
  The repair retains its Qt 6.11.0/1 gate, checks the native eviction symbol,
  and links matching GuiPrivate headers without altering installed Qt binaries.
  Added an Objective-C++ regression probe that resolves native placeholders and
  drains both construction/retirement autoreleases before the next search.
  Repeated partial/empty searches, native cell recreation, inserts/removes/sorts,
  library/transition tab switching, and final cell-ID cleanup all pass. The
  pre-fix reproduction intentionally crashed a test process, never the live
  library. Full build, all 41 ctests and isolated audio selftest pass; QA at
  /tmp/gravitino-library-search-qa.8jfdpe. All 275 protected transition/cache/
  catalog files matched their initial hashes before reopening the app. Existing
  scratch/editor changes and tmp/ preserved. Rebuilt process launched (PID 15522)
  but macOS is waiting on a new Music-library permission prompt before its window
  can be constructed (confirmed by startup sample and TCC logs); user asked to
  allow access. Not committed.

- 2026-09-18 (codex): **Editor action types, default Auto apply, and per-load stem reset.**
  Events no longer let a stale semantic cue/loop ID override a chosen non-cue
  control such as Stem Melody. Incompatible references clear, definitions remain
  intact, and continuous control changes preserve their ramp curve. Added Auto
  apply beside Apply, checked by default; combos and completed numeric/reference
  edits change only the working copy. Refresh/selection/Undo/Redo are guarded,
  unchanged Apply is a no-op, sorting retains selection, and invalid cue IDs
  show a non-modal explanation. Manual Apply remains available when unchecked.
  Deck loading resets all four stem gains under the render gate, only on the
  replaced deck; later stem attachment/transition automation still retain their
  intended values. Added synthetic UI/source-preservation/undo tests and stem
  replacement checks under active audio rendering. Full build, all 41 ctests,
  selftest and compact-window screenshot inspection pass; QA at
  /tmp/gravitino-editor-auto-apply-qa.4wKHqt. User files and tmp/ untouched.
  A parallel rerun hit the existing replay progress/timer assertion once;
  the complete serial rerun passed without changing that test.
  Existing scratch changes preserved. App not restarted (user may be editing);
  this work is not committed or pushed yet.

- 2026-09-17 (codex): **Continuous, band-limited platter scratch audio.**
  Touch-gated wheel motion now follows a bounded physical-position target with
  two 6 ms sample-clock smoothers, replacing callback-sized audio bursts and
  empty blocks between MIDI reports. A precomputed-table 64-tap adaptive sinc
  reader suppresses fast-scratch aliasing in either direction; gentle stationary
  gating and 64-frame touch/release de-clicks avoid held-sample DC and edge pops.
  Release retains the exact final wheel displacement, including reports before
  the next callback; seeks/reloads reset smoothing. Mouse fine-jog sensitivity,
  play/pause behavior, rim bending, loop clamps and recording controls stay intact.
  New synthetic audio regressions cover sparse packets, block-size independence,
  reverse/high-speed filtering, key-lock release, stem/PFL parity, bounds and
  finite-input safety. The existing output-recovery test now drains its callback
  before taking its cursor baseline, eliminating an asynchronous-stop test race.
  Full build, all 41 ctests and selftest pass. No user transitions, cues, grids,
  audio assets or tmp/ edited. Real-controller listening/feel remains a user check.
  Restarted the dev app and verified its main window (PID 99491). Not yet committed.

- 2026-09-17 (codex): **Output hot-plug recovery and default crossfader bypass.**
  AudioEngine now owns MIDI-independent output recovery, resolving default
  endpoint IDs and reinitializing stopped/interrupted/stalled streams on the
  GUI thread. Explicit missing outputs wait silently for reconnect rather
  than falling back to speakers. Deck state and preview leases survive;
  offline engines never acquire devices. A small mixer OFF checkbox defaults
  checked each launch; bypass retains centered equal-power gains, ignores
  crossfader moves, and is excluded from transitions. Re-enable starts at
  center with per-control hardware pickup; disabled crossfaders do not affect
  hardware sync scoring. Preview inherits the runtime bypass. Null-backend
  lifecycle regressions simulate stale-started and interruption recovery;
  pure tests cover default/pinned routes and callback watchdogs. Crossfader
  audio/UI/recorder/preview/pickup tests added. QA in
  /tmp/gravitino-audio-reconnect-qa.jYg3pz. Full build, all 40 ctests, selftest,
  compact rendered mixer inspection and diff checks pass. Recovery also
  preserves an exclusive editor preview lease. The user's saved output is
  External Headphones; physical unplug/replug validation remains a user check.
  No user transition files or song cues edited. Restart requested by user.

- 2026-09-17 (codex): **Full Like a G6 → Super Bass set delivered.** The
  approved queue includes both Animals tracks and the late Bad → Albatraoz
  exit: 47 songs / 46 transitions, 2:03:54.869. WAV, reusable local set queue
  and all chapter timestamps are in the user's Recordings folder, not Git.
  All embedded recipes/chapter offsets validate; all 226 protected recipe,
  cue-cache and catalog files remain unchanged. No internal silence gaps;
  the final ~19 seconds of silence originate in the Super Bass source asset.
  QA: /tmp/gravitino-giant-set-qa.oN2WLu. Build, all 38 ctests and selftest
  rerun successfully before checkpointing the set-recorder implementation.

- 2026-09-17 (codex): **Smooth EQ between set transitions + extended export.**
  Solo sections now interpolate actual LOW/MID/HIGH knob positions to the next
  outgoing captured setup, sharing the BPM ramp's elapsed-time interval. Exact
  endpoints prevent a setup-time EQ snap; missing targets/final tails retain
  their current EQ, and zero-duration audible EQ mismatches refuse export.
  Recorded timeline automation is unchanged. Renderer offline-set.v2 embeds
  separate eq_ramps; transition schemas/files remain untouched. GUI help and
  architecture updated. Audio regressions cover bass/mid boosts fading down,
  treble cuts fading up, exact targets, recipe preservation and no-gap refusal.
  Full build, all 38 ctests, selftest and compact UI check pass. Extended set
  has 28 songs / 27 unique portable links, Like a G6 → Don't You Worry Child,
  duration 1:15:48.883; WAV, local queue and timestamps are in Recordings.
  RIFF/manifest/count/target checks pass; silence scan found only the natural
  final tail. All source .transition/.gvt hashes and catalog match the initial
  snapshot. Two cue-cache files changed during the ongoing live session;
  this patch/export does not write them and they were left untouched. One
  separate authored fader change (Live While We're Young → FE!N, 1 → .813 at
  39:20.046) remains outside the requested EQ bridge. No app restart or push.
  QA and protected-file baseline: /tmp/gravitino-eq-set-qa.qzz6kw. tmp/ untouched.

- 2026-09-16 (codex): **Offline set recorder and first full-set WAV.** Added a
  separate Record set window with checkbox selection, ordered queue, unique
  song-list resolution, explicit compatible assets, stem preparation, saved
  local .set.json queues, cancellable worker export and an Open WAV button.
  Private ControlBus/AudioEngine/TransitionPlayer rendering shares Perform
  setup and semantic cues/loops, schedules event boundaries within one sample,
  and ramps BPM linearly in elapsed time over solo gaps. Authored automation
  remains unchanged. RIFF WAV has 48 kHz stereo 16-bit PCM, INFO/chapter tags and
  embedded full YAML recipes with exact frame timing and tempo ramps. Existing
  outputs, stale recipes/assets, disconnected/ambiguous chains, missing stems
  and invalid handoffs are refused. No live MASTER lease/device is taken.
  GUI is also independently runnable with --set-builder; --check-set and
  --render-set provide headless use. Live REC MASTER remains unchanged.
  Build, all 38 ctests (including native accessibility), selftest and compact
  rendered UI checks pass. Like a G6 → Call Me Maybe demo: 14 songs, 13 unique
  portable edges, 37:47.661, saved with its queue in the user's Recordings
  folder. WAV metadata/audio validation passed. During QA an older beatgrid
  persistence test added one dummy catalog entry; its catalog is now isolated
  and only that exact test entry was removed. All 216 protected transition,
  cue-cache and catalog files match their pre-work hashes afterward. tmp/
  was untouched. QA artifacts: /tmp/gravitino-set-qa.sl8rgX. The standalone
  Set Recorder is open; the live DJ app was not restarted. Work not yet pushed.

- 2026-09-16 (codex): **Lane-local automation deletion.** Deleting a knob/fader
  point selects the next point on the same deck/control, falling back to the
  previous point in that lane. An empty lane clears table/timeline selection
  and disables Delete; repeated keystrokes cannot spill into another control.
  Discrete action-card deletion and cursor/preview following are unchanged.
  Regression tests cover interleaved decks/knobs, equal beats, different curves,
  Delete/Backspace/buttons, empty lanes, backward fallback and Undo. Full build,
  all 36 ctests, audio selftest and diff checks pass. QA artifacts are in
  `/tmp/gravitino-lane-delete-qa.AaZi3r`. No user transition files or song cues
  edited; the existing app session was left running (restart to use the fix).

- 2026-09-16 (codex): **Reachable transition fields and precise loop/tempo editing.**
  Replaced the editor's clipped tab strip with a persistent section selector and
  Tempo / Setup, Cues / Loops and All fields shortcuts. Added incoming BPM/ratio
  inputs and a selected cue/loop start/end form with calculated loop length.
  Editable tables and YAML retain full double precision with shortest
  round-trippable decimal formatting. The searchable typed field tree
  shares the serializer's structured root, exposing all saved fields including
  unknown extensions and inert crossfader compatibility data. Edits validate
  through the existing parser, apply as one Undo step, refuse stale drafts,
  and remain in the working copy until Save; endpoint/identity Save As guards
  remain. Undo/Redo of endpoint changes also re-resolves preview audio. Added
  field/precision/validation/conflict regressions and compact editor GUI checks.
  Full build, all 36 ctests (including native accessibility), audio selftest,
  compact-window rendered inspection and diff checks pass. QA artifacts are in
  `/tmp/gravitino-fields-qa.X2JyLQ`. App gracefully restarted with the new build.
  No saved user transitions or permanent song cues edited by this patch.

- 2026-09-07 (codex): **Native table-refresh crash repaired.** Reproduced the
  crash with synthetic QTableView/proxy data, independently of music or the
  editor. Qt 6.11.0/1's Cocoa synthesized elements borrow a table accessibility
  ID but delete it during cleanup, recursively invalidating table/cell objects.
  Added a version/layout-checked, process-local native compatibility repair in
  `QtAccessibilityWorkaround.mm`, installed before widgets at app startup.
  Keeps accessibility, sorting, notifications and selection working; installed
  Qt binaries and all user transition/cue data remain untouched. Added
  offscreen and native regression tests covering cached/native cells,
  sort/filter/insert/remove/reset, window destruction, 100 actual library
  playback switches, format toggles/reloads and unchanged fixture hashes.
  The native `--unpatched` diagnostic still reproduces the old crash.
  Full build, all 35 ctests and audio selftest pass; selftest output is in
  `/tmp/gravitino-crash-qa.AgxSgH`, not the repository. GUI not reopened.

- 2026-09-07 (codex): **Editor drag alignment guides.** Cue/loop markers,
  labels, action cards and automation points now show a cyan center line
  through both waveforms during a drag, with a visible-viewport beat readout.
  Guides follow the actual snapped/clamped position and the chosen unrolled
  loop pass. Discrete action cards also preview their movement before release.
  Added rendered-pixel drag tests for offset grabs, snapping, Option bypass,
  loop clamping/repeated cues, action movement, release cleanup and undo.
  Full build, all 33 ctests, rendered visual inspection and diff checks pass.
  No user transition files or song cues edited; GUI not restarted.

- 2026-09-07 (codex): **Editor clarity and shared playback.** Removed the
  editor's duplicate event scheduler and dispatch; its private engine now uses
  TransitionPlayer with an external render clock. Extracted shared live/Tutor/
  preview setup and Perform entry positioning. Preview and transport trace use
  the outgoing anchor/rolling transport rather than historical snapshot
  position/playing, without rewriting those fields. Preview copies role-mapped
  live key lock, trim and crossfader; player ramp starting-value lookup now
  includes FX/stems. The preview cursor follows consumed ring timestamps, not
  buffered-ahead rendering; cursor preparation ends within one sample.
  GUI separates WHEN/WHERE, explains launch/ramp/value semantics, links to
  source definitions, derives non-authoritative outgoing snapshot cells, and
  defaults drag snapping off. Inspector timing edits can shift an entire cue
  launch gesture in one undo step, with a raw-event opt-out. Controller hints
  collapse. Synthetic audio/role-order and real editor MASTER-ring parity
  regressions added. Live GUI-timer jitter, PRIME's deliberately retained
  tempo, and pre-existing DSP history remain outside sample-exact parity;
  audio-clock scheduling is still needed for that stronger guarantee.
  No user transition files, permanent cues, or existing tmp/ work modified;
  GUI has not been restarted. Full build, all 33 ctests, offline selftest,
  compact offscreen editor inspection, and git diff checks pass. Real editor
  ring audio matches reference Perform rendering within 1e-6 at identical
  clock steps; the separate four-case core test covers key lock and deck order.

- 2026-09-07 (codex): **Virtual FLX4 knob orientation.** Corrected the shared
  clockwise knob sweep so 50% points to 12 o'clock, with minimum lower-left
  and maximum lower-right. Live pointers, Tutorial targets, and pickup markers
  now share the same geometry; audio/control values are unchanged. The app
  build and offscreen rendered-pixel regressions pass for both decks, FX wet,
  headphone mix, and guidance markers. GUI not restarted.

- 2026-09-07 (codex): **PRIME missed-entry loop race.** Reproduced a player
  staying armed with the incoming deck stopped after two failed BPM preflights
  and a successful retry: the entry immediately before LOOP OUT was crossed
  and wrapped entirely between scheduler polls. Deck now publishes cumulative
  source seconds wrapped by committed forward renders; PRIME uses that distance
  to detect the missed crossing and preserves elapsed transition beats. Every
  arm seeds a fresh baseline, and seeks/paused renders cannot fabricate wraps.
  Regression checks cover both deck directions, key lock on/off, several wraps
  between polls, re-arming, and real incoming PLAY after failed UI attempts.
  Full build, all 32 ctests, isolated headless selftest, and diff checks pass.
  No user transition files, song cues, or existing tmp/ work changed; GUI not
  restarted. This is one confirmed cause of the reported intermittent symptom;
  the user's exact run/Tutor mode has not yet been confirmed.

- 2026-09-07 (codex): **Explicit CUSTOM banks and tempo-target remapping.**
  Each deck's CUSTOM pads now have a fixed-size NORMAL / TRANSITION selector.
  NORMAL exposes editable track loops/custom audio; TRANSITION clearly marks
  protected temporary cues/loops. Switching updates input/LEDs, releases held
  pads in the original bank, and leaves replay slots and permanent metadata
  intact. Routine bank refreshes retain the user's selection. PRIME's amber
  overlay cache now includes projected positions and refreshes immediately
  after UI/MIDI tempo-range changes, so previously saturated targets move
  into the wider range without changing the target ratio or playback BPM.
  The application build, focused offscreen UI regression (both banks/decks,
  menu access, release safety, geometry, and both tempo limits), and diff
  checks pass. No user transition/cue files changed; app not restarted.

- 2026-09-07 (codex): **WET highlight routing and quieter graph labels.**
  Hardware pickup now uses the shared deck/mixer control lookup, fixing the
  missing highlight on the deck WET knobs. The UI regression checks pickup
  visibility on both decks plus PRIME target values and clearing after WET
  matches. Graph edge labels are smaller, faint captions with no box or border.
  The application build, focused offscreen UI regression, and diff checks pass.

- 2026-09-07 (codex): **Editor event following and cue-style audition.** A
  timeline cursor placement or moving preview now selects, centers, and opens
  the next executable event in the Events inspector; after the last action the
  final row remains visible. Delete-button and keyboard Delete operations move
  directly to the next visible event (or the previous one at the end), skipping
  inert crossfader compatibility rows. Preview now keeps a stable audition cue
  across pause/resume, and STOP, natural completion, or momentary C release
  returns the playhead and event sequence to it. The button reads PLAY FROM
  CURSOR (C), and C/Space/Delete work even after a button or table was clicked
  while editable fields keep normal input. The offscreen UI regression covers
  cursor following, repeated deletion, button-focused shortcuts, and cue
  return.

- 2026-09-07 (codex): **Named transition-graph edges.** Every directed edge
  now carries and displays its transition name in a compact high-contrast pill.
  Labels retain a stable on-screen size while zooming, dim and brighten with
  longest-route highlighting, follow distinct parallel curves, and fall back
  to “Untitled transition” when legacy metadata has no name. The graph model
  keeps the chosen logical edge's name, including portable-over-legacy
  deduplication. Focused graph and offscreen UI tests cover name propagation
  and label population.

- 2026-09-07 (codex): **Serialized-loop Transition Editor waveforms and
  keyboard audition.** The editor now derives per-deck canonical transport
  traces from initial state plus resolved timeline events, lays audible loop
  passes out serially on the shared master-beat ruler, labels repeated passes,
  and keeps stopped spans dark. Its stacked lanes use the same low/mid/high
  waveform colors and strong/ordinary beat overlay as the live detail view;
  unused saved loops remain definition overlays and no new data is serialized.
  Plain wheel input pans horizontally and Command-wheel performs cursor-
  anchored zoom. Timeline event clicks now open and scroll the Events
  inspector, show the corresponding canonical track beat, and retain the same
  event after beat edits re-sort the list. Held C auditions the whole mix from
  the cursor, release returns, Space latches CUE+PLAY, and ordinary Space
  toggles preview without stealing keystrokes from editor fields. Pure trace
  tests cover loop passes/resizing/exit, semantic cue launch, and corrected
  asset BPM; the offscreen UI regression covers event selection, navigation,
  and keyboard preview. Verified with a full build, all 32 CTest targets, the
  offline audio/replay/loop/stem self-test, and `git diff --check`. The rebuilt
  app is running; as with the preceding Qt check, the macOS accessibility
  bridge timed out before it could expose the raw non-bundled window tree.

- 2026-09-07 (codex): **Crossfader-safe transitions, guided PRIME, and hardware
  ghost state.** Crossfader setup and events remain parseable and round-trip
  unchanged in legacy files but are now inert across recording, replay,
  Tutorial, summaries, waveform cues, the editor, and previews; new transitions
  omit them and editor templates blend with channel faders. PRIME guidance now
  carries exact amber slider/dial targets, persists across failed preflights,
  and clears resolved controls individually. Tutor setup preserves all
  hardware-facing musical controls, while live green targets show the authored
  step/linear/S-curve state without changing audio. The mixer status strip now
  reports hardware/software sync, exposes cyan hardware ghosts, and provides a
  session-only FREEZE HW mode with independent soft pickup on unfreeze; Tutor
  and manual freeze are mutually exclusive. Event Sequence countdown tracks
  are scaled by each row's interval to the next distinct action (or authored
  end), with zero-duration rows left unfilled. Verified with a full build, all
  31 CTest targets, the offline `--selftest`, `git diff --check`, and the
  1200x720 offscreen UI regression. The macOS accessibility bridge timed out
  before returning the standalone Qt window tree, so the rebuilt app remains
  running for the final live visual check. Follow-up correction: SHOW HW is a
  checkbox, and a dedicated GET HW STATE button re-polls the connection and
  reports how many input-only controller positions have actually been seen;
  untouched controls remain honestly unknown until moved once. All three
  hardware-state controls are disabled without a connected controller. The
  Tutor surface now mirrors the FLX4 transport stack (small SHIFT above CUE
  above the larger PLAY/PAUSE) on both decks and removes the invented VINYL
  MODE button. PRIME loop failures now give an exact physical instruction
  instead of `B loop on/off`; Tutor preparation preserves an active loop and
  its bounds so it cannot silently clear the mismatch before validation.

- 2026-09-06 (codex): **Playing-track library recommendations.** A default-on
  Recommended checkbox now groups Library rows around either playing deck:
  exact Camelot key plus inclusive +/-10 native BPM first, BPM-only second,
  and all remaining tracks last. Playing songs do not recommend themselves;
  with two active decks, each candidate uses its best match. The selected
  column/direction remains the within-tier order, and subtle separators appear
  only between populated tiers. The Transitions table also separates its
  pinned playing-FROM group from other edges. Matching rules live in a pure
  model with boundary, missing-key, self-match, and two-deck regression tests;
  the compact UI test covers the default checkbox. Verified with a full build,
  all 31 CTest targets, the offline `--selftest`, and `git diff --check`.

- 2026-09-05 (codex): **Portable-first transitions, Undone smart folder, and
  natural library sorting.** The Transitions tab now starts with `.transition`
  enabled and legacy `.gvt` disabled. The Library crate sidebar has an
  automatically refreshed Undone folder containing analyzed canonical songs
  with neither incoming nor outgoing transition links; it reads the full
  transition store regardless of the table's format checkboxes. BPM and
  duration now sort as numbers, and Camelot keys sort by numeric wheel position
  plus A/B rather than lexicographically. Focused regressions cover the default
  filter, smart-folder presence/reverse-graph classification, and `2 / 10 /
  100`, `1A / 2A / 10A`, and duration ordering.
  Verified with a full build, all 30 CTest targets, the offline `--selftest`,
  and `git diff --check`.

- 2026-09-04 (codex): **Live deck songs in transition graph.** The graph now
  identity-matches the tracks loaded on Deck A and Deck B against transition
  endpoints and keeps them marked with the standard cyan/magenta deck colors,
  outer rings, and A/B badges. Polling runs only while the separate graph
  window is visible, covering library, controller, replay, and direct loads;
  route-hover styling remains independently visible. Verified with a full
  build, all 29 CTest targets, the offline `--selftest`, and `git diff --check`.

- 2026-09-04 (codex): **Graph drag crash fix.** A live macOS crash report
  identified Qt's Cocoa cursor-image conversion in the graph's mouse-down
  cursor swap, not the force layout or route model, as the fault. Runtime
  cursor changes were removed from both node dragging and empty-canvas
  panning. The UI regression now performs full press/move/release gestures for
  both paths and verifies that the node and viewport actually move. Verified
  with a full build, all 29 CTest targets, the offline `--selftest`, and
  `git diff --check`.

- 2026-09-04 (codex): **Force-directed transition set planner.** Library >
  Transitions now places Graph immediately left of New, consuming only search
  field stretch space, and opens a separate resizable window. Song arrangements
  are title-labeled nodes; transitions are curved directed edges with duplicate
  legacy/converted counterparts collapsed but genuinely distinct parallel
  transitions retained. A gentle repulsion/spring simulation plus dragging,
  panning, and zooming makes the layout self-organizing. Hover highlights the
  longest-duration feasible non-repeating route and shows its titles and time
  to the end. The estimate carries saved incoming/outgoing beats between edges,
  excludes transition points already passed on arrival, accounts for authored
  transition length/master BPM, and includes the terminal track tail. Pure
  timing/cycle/identity tests and an offscreen test cover button placement,
  separate-window creation, graph population, and hover routing. Verified with
  a full build, all 29 CTest targets, the offline `--selftest`, and
  `git diff --check`.

- 2026-09-04 (codex): **Graph zoom refinements.** The transition planner now
  has a 35–250% zoom slider across its top, synchronized with cursor-anchored
  wheel zoom. A wheel notch changes scale by only 4% for gentler navigation.
  Hover continues to highlight the complete route in the graph, while its
  text readout has been reduced to the route status and estimated time to end
  rather than repeating every song title. Verified with a full build, all 29
  CTest targets, the offline `--selftest`, and `git diff --check`.

- 2026-09-04 (codex): **Transition cue guidance and playback safeguards.**
  Human mode now defaults to a SHOW CUES checkbox that places every condensed
  action start on the relevant deck's overview and zoomed waveforms; explicit
  teaching labels stay visible on both. Portable semantic cue-ID sequences are
  now folded as HOT CUE → PLAY → release even with unrelated mixer/other-deck
  events interleaved, and the displayed pad follows temporary CUSTOM-bank
  allocation. Stem-dependent transitions warn in the main setup row, expose a
  PREPARE STEMS action for each affected physical deck, and gate Perform/Prime
  until the required stems are attached. The editor's Preview crash was traced
  to Qt's macOS application-wide override-cursor creation and fixed by removing
  that unrelated cursor mutation; a regression now clicks Preview, confirms
  the exclusive MASTER lease, and stops it. Editor endpoint resolution also
  accepts compatible tracks already loaded on the decks while the library scan
  catches up. Verified with a clean build, all 28 CTest targets, the full
  offline `--selftest`, `git diff --check`, and the running rebuilt app. The
  macOS accessibility bridge timed out before returning its live widget tree;
  the offscreen regression therefore remains the geometry-level check.

- 2026-09-04 (codex): **Canonical beat counters and linear mouse jog.** Each
  72 px platter now has a centered two-decimal canonical track-beat counter,
  including fractional/negative beats and local catalog offsets, with a dash
  for unloaded or invalid grids. Mouse jogging is an incremental projection:
  bottom-left advances, top-right rewinds, perpendicular movement is ignored,
  and sensitivity is exactly 0.2 ms per projected pixel. The disc still rotates
  from actual playback position and the mouse path emits `PlatterScratch`
  without `PlatterTouch`, so playing decks keep playing and paused decks stay
  paused. During a drag it shows a subtle diagonal guide and direction marks.
  Long transient CUSTOM feedback is now fixed-height, horizontally ignored,
  elided in place, and retained in its tooltip, preventing the former 3.5-second
  deck-width/layout jump. The compact-window UI regression covers canonical
  beat formatting, feedback geometry, both jog directions, reversal,
  perpendicular motion, rotation tracking, and transport preservation.
  Verified with a full build, all 28 CTest targets, the offline `--selftest`,
  `git diff --check`, and a live compact-window pass showing a moving
  fractional beat on Deck A, a negative beat on Deck B, and stable controls
  while the CUSTOM message was visible.

- 2026-09-04 (codex): **Visual transition editor and isolated auditioning.**
  New/Edit now opens one full-size typed editor with synchronized outgoing and
  incoming waveforms, master-beat ruler, discrete-action and per-control
  automation lanes, selectable snapping with Option bypass, exact event and
  initial-state inspectors, semantic cue/loop/label editing, advanced safe
  YAML, and undo/redo. Timeline points, labels, cue markers, loop edges, and
  an explicit authored END beat are draggable. New recordings write
  `performance.end_beat` with required `timeline-end.v1`; older files retain
  their last-event-plus-one-beat completion behavior. Preview reconstructs
  exact cursor state in a private two-deck graph and leases MASTER through a
  lock-free ring while the live workspace is frozen, with stem preparation
  required when relevant. Mouse controls can add actions or punch-write and
  thin touched automation streams. Autosave/recovery drafts, source-hash
  conflict handling, schema validation, extension preservation, and forced
  Save As for legacy or endpoint-changing edits protect source files. Verified
  with a clean build, all 28 CTest targets, the full offline `--selftest`,
  `git diff --check`, and an offscreen test that opens the real editor window.
  The final audible/dragging smoke pass remains pending because the Mac was
  locked during Computer Use.

- 2026-09-04 (codex): **Transition-owned saved-loop slots.** Portable YAML now
  stores semantic saved-loop IDs plus canonical IN/OUT beats under
  `performance.loops`; timeline events use `deck.transition_loop` and
  `loop_id`. Cues and loops share the isolated eight-pad CUSTOM bank, replay
  preserves press/PLAY/release and live-arm behavior, and neither recording nor
  playback overwrites the song's permanent slots. New recordings capture the
  loop definition on first use. The safe parser preserves unknown loop fields,
  validates ranges/references and the combined per-endpoint pad limit, and
  advertises `temporary-loops.v1`. The recovery command
  `--upgrade-transition-loops` atomically promotes unambiguous older portable
  copies from their captured initial loop range while leaving `.gvt` sources
  untouched. All 12 saved-loop-dependent portable files in the local library
  were upgraded successfully; all 28 `.gvt` source hashes remained unchanged,
  and an idempotence rerun upgraded zero files. Verified with all 27 CTest
  targets, the full offline `--selftest`, and `git diff --check`.

- 2026-09-04 (codex): **Non-destructive analysis-cache migration and harmonic
  BPM fix.** Cached detector output is now stored separately from the effective
  beat grid with an explicit source marker. Schema/analysis upgrades merge
  around protected grids, hot cues, and saved loops; unmarked historical
  records are protected conservatively. Beat analysis now evaluates 3:2 and
  4:3 candidates in addition to octave aliases, correcting the observed Baby,
  Turn Down for What, Party In The U.S.A., and Yeah! detections against the
  actual local audio. A regression test forces an old-cache upgrade and checks
  that its manual grid and performance metadata survive. No transition-file
  schema or replay semantics changed.

- 2026-09-04 (codex): **Side-by-side legacy/portable migration testing.** The
  Transitions tab now has independent `.gvt` and `.transition` checkboxes,
  both enabled by default, and retains each source as a distinct filterable
  row. `--convert-transitions` atomically creates only missing portable copies,
  records their stable legacy source identities, never overwrites `.gvt`, and
  is idempotent. All 28 existing legacy transitions in
  `~/Music/Gravitino/Transitions` were converted successfully: the directory
  now contains 28 `.gvt` and 28 `.transition` files. Verified with all 27
  CTest targets, the full offline `--selftest`, `git diff --check`, an
  idempotence rerun that created zero additional files, and a live compact-view
  check confirming the bottom filter row remains visible.

- 2026-09-04 (codex): **Portable `.transition` YAML, arrangement catalog, and
  semantic cues.** New recordings use deterministic safe-subset YAML with
  typed endpoint evidence, canonical fractional beat coordinates, exact
  timeline/initial state, capability requirements, unknown-field preservation,
  and transition-owned cues. Legacy `.gvt` remains readable; editing creates a
  separate UUID-backed portable copy. The local catalog groups MP3/FLAC/WAV/
  AIFF assets by encode-tolerant structure plus musical assumptions, retains
  confirmed bindings/constant beat offsets, and rebuilds song↔transition edges
  without touching audio tags. Portable matching prioritizes confirmed
  bindings, structural fingerprints, and checked ISRC/MusicBrainz IDs;
  metadata-only matches require confirmation. Semantic cues occupy an isolated
  temporary CUSTOM bank and never overwrite permanent track cues. Verification
  passed with a clean Release configure/build, all 27 CTest targets, the full
  offline `--selftest`, and `git diff --check`. The codec test covers WAV,
  FLAC, 96 kbps MP3, AIFF, plus a gain-reduced 44.1 kHz FLAC with 750 ms of
  leading silence (0.996 structural similarity). A live macOS smoke check
  confirmed the Human event table and status-bar library-toggle placement.

- 2026-09-03 (codex): **Mouse-only hot-cue latch and platter.** Every deck now
  shows a rotating 33⅓-RPM-positioned disc. Dragging it in either direction
  emits the same touch-gated scratch controls as the FLX4, allowing precise
  positioning and resuming playback on release when it was previously
  running. A mapped HOT CUE can be held with the left mouse button, dragged to
  the highlighted PLAY target, and released to reproduce the controller's
  HOT CUE + PLAY latch. Ordinary release over the pad remains momentary. The
  UI regression test sends real mouse events through both interactions and
  checks preview, latch, scratch movement, and transport restoration.
  Verified: clean build, ctest 23/23, full `--selftest`, and
  `git diff --check`.
  Follow-up: mouse platter sensitivity is intentionally fine-only. The later
  diagonal implementation applies 0.2 ms per projected pixel directly without
  pausing, including during automated transition replay, and leaves paused
  decks paused. FLX4 touch/scratch behavior is unchanged.

- 2026-09-03 (codex): **Permanent right-side library toggle.** The Show/Hide
  Library button now sits flush right immediately before the controller
  connection status. It is a permanent status-bar widget, so opening Tutor
  View or any other transient message cannot cover it. The offscreen UI test
  checks both its ordering and its visibility while a message is active.

- 2026-09-03 (codex): **Row-level transition timing guidance.** During both
  Human and Raw Perform/Tutorial runs, the Event Sequence overlays a
  translucent progress fill on the most recently reached row and completes it
  exactly when the next distinct action is due. Equal-beat actions are treated
  as simultaneous instead of receiving fake countdown time. Every sequence
  now begins with a derived beat-zero `Transition starts — no action` row,
  giving the first real action the same visual runway; it cannot be labeled or
  replayed and is never persisted to `.gvt`. Focused tests cover timing math,
  both table modes, the synthetic row, and live mode switching. Verified:
  clean build, ctest 23/23, full `--selftest`, and `git diff --check`.

- 2026-09-03 (codex): **Human event sequence and compact library control.**
  The library Show/Hide button now shares the status bar with REC MASTER,
  reclaiming the lower workspace footer. Event Sequence defaults to a
  five-column Human view with track-relative beats, role-separated actions,
  values folded into readable instructions, stream-aware continuous ranges,
  overlap pairing, and HOT CUE → PLAY → release launch recognition. HUMAN/RAW
  switches views without changing replay data; Raw preserves the previous
  table and every Human row retains its source indices for tutorial
  highlighting and cue selection. The `.gvt` v1 format is unchanged. Verified:
  clean build, ctest 23/23 (including new summary and offscreen widget-layout
  coverage), full `--selftest`, and `git diff --check`. The macOS Computer Use
  bridge still times out while reading the live Qt hierarchy, so the automated
  widget assertions replace—not claim—a screenshot-level visual inspection.

- 2026-09-03 (codex): **Corrected Tutor placement, library toggle, and `.gvt`
  editing.** TUTOR VIEW now opens a large virtual FLX4 only in the lower-left
  workspace, below the full-width detailed waveform. The deck/mixer and
  waveform regions remain unchanged; only the right-hand stack of transition
  controls, event sequence, and library narrows. The library stays available
  during Tutor and has a persistent Show/Hide control, subsequently moved into
  the status bar to save space. Transition rows
  expose Edit/Rename/Delete on right click with confirmation before deletion,
  while the event-sequence header has a matching Edit Transition button. The
  editor validates the plain UTF-8 source before using the existing managed
  store update/rename paths. `TRANSITION_FORMAT.md` now documents the v1
  sharing boundary: tracks are not embedded, HOT CUE/CUSTOM setup can remain
  machine-local, and beatgrid/stem differences matter. Verified: clean build,
  ctest 21/21, full `--selftest`, and `git diff --check`. The macOS Computer
  Use bridge timed out while reading the large live Qt hierarchy, so a final
  human visual smoke test remains appropriate.

- 2026-08-26 (codex): **Compact transition sequence and large Tutor layout.**
  PRIME no longer checks or prepares the live crossfader; the recorded mixer
  value remains a beat-zero replay action. Selecting a transition now leaves
  yellow waveform event markers clear until the DJ explicitly selects an
  event row. The visible sequence summarizes each outgoing/incoming EQ band
  and crossfader move to start/end while retaining every checkpoint for exact
  replay. Library > Transitions is the canonical edge picker, with Rename and
  Delete beside `Search transition edges…`; the redundant matching list is no
  longer rendered, and the event sequence is a permanent full-width lower
  panel. This first placement was superseded on 2026-09-03: Tutor now occupies
  the lower-left workspace without changing the deck row or waveform. Its next
  summarized row is highlighted gold and scrolled into view. Normal deck
  controls place the narrowed pads/mode column beside compact
  Loop/Jump, FX, and Stems rows. Verified: clean build, ctest 21/21, full
  `--selftest`, and `git diff --check`. Live Computer Use inspection remains
  pending because the Mac was locked.

- 2026-08-22 (codex): **PRIME reachability and takeover lifecycle fix.** A
  future outgoing loop no longer blocks PRIME merely because the transition
  entry lies before LOOP IN; readiness now asks whether the live transport can
  actually reach the entry. This fixes the saved Titanium → Don't You Worry
  Child topology (current beat before entry, loop at beats 448–464). Failed or
  aborted PRIME/PERFORM attempts now cancel provisional FLX4 tracking instead
  of falsely entering `FLX4 INPUT FROZEN`; pickup is finalized only after a
  genuinely completed transition. PRIME failures also remain visible as a
  persistent, actionable `PRIME not armed` reason instead of silently
  disappearing. Verified: clean build, ctest 21/21, full `--selftest`, and
  `git diff --check`.

- 2026-08-22 (codex): **Focused beat grid and synchronized overview cursor.**
  Stacked/detail waveforms now draw ordinary beat lines at substantially
  higher opacity and distinguish every four-beat downbeat with a brighter
  1.8 px line. Compact overview waveforms intentionally contain no beat lines.
  Their playhead now follows every position change at 30 Hz even while paused,
  including Beat Jump and detailed-waveform drag/scratch navigation. Verified:
  clean build, ctest 21/21, `git diff --check`, and restarted the app.

- 2026-08-21 (codex): **Direction-aware transition lifecycle.** The selected
  transition no longer falls back to pre-transition readiness after successful
  replay. The panel retains the exact transition file plus its physical FROM
  deck, reports armed/running/done phases, and finishes with an explicit
  `FROM “track” on Deck X → TO “track” on Deck Y` handoff. Successful
  completion clears pre-state mismatch highlights; abort, selecting another
  edge, recording, Match Setup, or starting another replay returns to preflight
  intentionally. Verified: clean build, ctest 21/21, full self-test, and
  `git diff --check`.

- 2026-08-21 (codex): **Serato tempo ranges and visual setup mismatch
  guidance.** Replaced the fixed ±8% tempo mapping with persisted per-deck
  ±8/±16/±50% choices, preserving the current effective BPM when changing
  range. The on-screen tempo column provides all three choices and FLX4 SHIFT
  + BEAT SYNC (`90/91 60`) cycles them; physical fader input uses the selected
  range. Selected-transition readiness now emits exact mismatched controls and
  overlays the corresponding tempo, fader, EQ/filter, crossfader, FX,
  Quantize, and stem widgets in pulsing amber. Highlights follow CLOSE ENOUGH
  tolerances live, clear when corrected, and reappear after overshoot. Verified:
  clean full build, ctest 21/21, full audio/transition/loop/stem self-test,
  `git diff --check`, visual inspection of both ±8% range buttons in the live
  layout, and a single-process restart with the FLX4 connected.

- 2026-08-21 (codex): **Manual PRIME BPM, armed CUSTOM loops, and per-deck key
  lock.** Checkpointed and pushed all prior work as `05df27f`. PRIME now leaves
  the playing/outgoing deck's effective BPM untouched and, when it is outside
  strict or CLOSE ENOUGH tolerance, asks for the exact manual BPM target and
  accepted margin. Its synthetic beat-zero outgoing tempo restore is also
  suppressed after arming, without dropping genuine recorded tempo moves.
  A populated CUSTOM loop pressed during normal playback now arms in place and
  wraps only after transport reaches OUT; paused decks retain hold-preview and
  PLAY-latch behavior. Added a persisted KEY LOCK checkbox per deck backed by
  vendored MIT Signalsmith Stretch DSP; it preserves pitch under tempo change
  while coarse scratch remains vinyl-like. Focused tests cover transition tempo
  preservation, both CUSTOM paths, and a 440 Hz source at +8% measuring 475 Hz
  unlocked versus 440 Hz locked. Verified: clean full build, ctest 20/20,
  full audio/transition/loop/stem self-test, `git diff --check`, and one running
  instance of the verified binary.

- 2026-08-19 (codex): **Transition identity, negative hot-cue, and replay-latch
  fixes.** Operational transition matching now requires a fingerprint or
  title+artist match; duration within 1.5 seconds remains diagnostic only and
  can no longer select/auto-load a transition, prioritize an unrelated FROM
  track, or trigger another song's hot-cue deletion warning. Missing recorded
  hot-cue mappings now use NaN internally, so finite negative beats before the
  detected first downbeat serialize, parse, and validate normally. Incoming
  PLAY still restores the recorded anchor when standalone, but when pressed
  during a held CUE/HOT CUE/CUSTOM preview it latches the already-advanced
  position instead of rewinding to the preview start. Regressions cover a
  0.7-second duration collision, `b2 = -17`, the recorder's negative-grid path,
  and delayed hot-cue→PLAY replay. Verified: clean full build, ctest 19/19,
  full self-test, and `git diff --check`.

- 2026-08-19 (codex): **FLX4 cue-output hot-plug recovery and headphone test.**
  Diagnosed silence with live CoreAudio state: the four-output FLX4 was alive
  but its audio device had never started while System Default/MacBook speakers
  owned master. Gravitino now retries the separate phones 3/4 stream every two
  seconds while MIDI is connected, reinitializes stale/stopped USB endpoints,
  and logs actual init/start errors plus client/device channel maps. Settings >
  Audio Output now includes a quiet, phones-only two-second test tone. The live
  probe verified CoreAudio's named MASTER L/R and PHONES L/R channels, an
  identical miniaudio channel map, active 48 kHz output, and 0.12 signal at the
  FLX4 callback; the user heard the tone. Restored System Default for MacBook
  master + FLX4 cue and restarted one verified process. Build, ctest 19/19,
  full self-test, and `git diff --check` pass.

- 2026-08-19 (codex): **Hold-preview CUSTOM loops, trim-free transitions,
  FLX4 meters, and live full-board tutor.** Saved-loop pads now press-to-preview,
  release-to-return, and latch when PLAY is pressed during the hold, matching
  hot-cue/CUE semantics; explicit `saved_loop_1..8` press/release events make
  that reproducible in transitions. New transition snapshots/events exclude
  TRIM, and replay ignores legacy trim automation. The controller's documented
  five-segment channel meters now receive post-EQ/filter/FX, pre-fader peaks.
  Tutorial renders a substantially larger, beginner-facing FLX4 surface with
  circular CUE/PLAY, all pad/loop/browser/mixer/cue/Smart/Beat-FX controls,
  live LEDs and meters; its prose/countdown/reset guidance moved to the right
  panel above CLOSE ENOUGH. Post-transition pickup compares the actual last
  hardware state, arms only absolute controls the replay changed, and keeps all
  original targets provisional until they are simultaneously in tolerance, so
  an overshot knob is highlighted again. Verified: clean build, ctest 19/19,
  full audio/transition/loop/stem self-test, and `git diff --check`. Computer
  Use timed out reading the large Qt window, so a physical visual/controller
  smoke test remains appropriate.

- 2026-08-19 (codex): **Centered mixer, compact CUSTOM pads, and persistent
  tutorial view.** Checkpointed all prior work as commit `ecdb7c2`, then moved
  the FLX4-ordered channel volume/EQ/filter mixer out of the transition
  workspace and into a compact center panel below the deck overview-waveform
  baseline. PLAY/CUE/SYNC/QUANT/GRID are fixed compact widths; the normal pad
  modes are a tight 2×2 grid; the combined bank is now presented simply as
  CUSTOM with no Saved Loops menu label. TUTOR VIEW now opens without seeking
  or playing and covers only the transition list + event sequence horizontally,
  extending over the library while leaving Perform/Prime visible. With the
  view open, Perform starts up to eight beats before the anchor for a real
  countdown, while Prime arms the same guided mode against live playback.
  New recordings retain a human-readable `via=performance_pad_N@mode` gesture
  beside the resulting state event, so captured-loop starts are taught as the
  actual CUSTOM pad rather than PLAY. The event sequence exposes the gesture,
  virtual pad clicks execute it, and missing CUSTOM loop mappings warn. Every
  UI/MIDI hot-cue deletion path now warns before removing a cue referenced by
  any transition. Verified: clean build, ctest 19/19, full
  audio/transition/loop/stem self-test, and `git diff --check`; a physical
  FLX4 layout/tutorial smoke test remains appropriate after restart.

- 2026-08-18 (codex): **Post-transition FLX4 pickup gate and tutorial motion
  coaching.** Perform captures every automatic absolute-control change and,
  at the final event, compares Gravitino with the FLX4's last physical TEMPO,
  channel-fader, TRIM, HIGH/MID/LOW, FILTER, and crossfader positions. Any
  mismatch freezes the complete controller input link; only target pickup
  moves are consumed until all controls reach/cross software truth, preventing
  the next touch from causing an audible jump. A blinking white status alert
  shows hardware→target values while affected virtual controls receive a
  pulsing white-static veil. Software edits retarget safely and disconnect
  clears the gate. Tutorial's virtual FLX4 now animates continuous controls
  from the last observed hardware position toward a white target marker and
  keeps the prompt until the target is reached. Verified: build, ctest 19/19,
  full audio/transition/loop/stem self-test, and `git diff --check`; physical
  FLX4 feel/visibility smoke test remains appropriate after restart.

- 2026-08-18 (codex): **FLX4-ordered virtual mixer.** Replaced the unusual
  side-by-side TRIM / stacked-EQ / FILTER arrangement with one uninterrupted
  `TRIM → HIGH → MID → LOW → FILTER` vertical stack per channel. Deck B now
  mirrors deck A, placing both channel faders next to the center crossfader,
  and symmetric spacing keeps the mixer centered without reclaiming horizontal
  room from transitions. Verified visually in the running app, clean build,
  ctest 18/18, and `git diff --check`.

- 2026-08-18 (codex): **Loop- and tempo-exact transition replay.** The
  transition timeline is now a monotonic musical clock, independent of the
  outgoing track position that wraps backward inside a loop. New recordings
  retain six-decimal BPM, tempo-ratio, anchor, loop/hot-cue, and event-time
  precision instead of rounding tempo to 0.001. Perform/Tutorial rebase every
  recorded tempo event against the currently loaded native BPM, preserving the
  actual recorded effective BPM after regrid/rescan changes. Complete
  snapshots persist and restore each deck's Quantize state, and mid-transition
  Quantize toggles are recorded, so manual loop boundaries reproduce their
  original snapping behavior. Regression coverage simulates a loop wrap,
  verifies exact incoming anchor seek, Quantize restoration, later tempo-event
  rebasing, and recorder precision. The legacy Clarity → Party Rock file still
  requires re-recording: its old missing incoming PLAY time and rounded ratio
  cannot be reconstructed from data that was never saved. Verified: clean
  build, ctest 18/18, full audio/transition/loop/stem self-test,
  `git diff --check`, and a single-process restart of the verified binary.

- 2026-08-18 (codex): **Deterministic replay and draggable compact mixer /
  transition layout.** PERFORM now treats incoming PLAY as authoritative:
  when its recorded beat arrives it seeks to `anchor_to` before starting,
  regardless of live deck drift. An incoming deck recorded as already rolling
  is restored and started from its initial beat at transition beat zero.
  Recordings missing any incoming start gesture are rejected with a clear
  re-record message instead of silently omitting the new track. Integration
  coverage proves deck B stays stopped before the due outgoing beat, then
  starts at the exact TO position, and also covers initially rolling pre-state.
  Mixer HI/MID/LOW knobs now stack vertically. Persistent draggable splitters
  resize mixer/transition, transition list/event sequence/controls, and the
  transition/library height. Verified: clean build, ctest 18/18, full
  `--selftest`, and `git diff --check`.

- 2026-08-18 (codex): **Saved-loop starts are transition-recordable.** The
  “clarity to party rock” file proved that its incoming deck began audibly but
  contained no `play` event: its direct saved-loop retrigger bypassed the
  recorder, and `anchor_to` was inferred only when LOOP EXIT arrived 39.740
  beats later. A successful combined sampler/saved-loop retrigger now publishes
  an idempotent PLAY after seeking, capturing the event time and exact loop IN
  beat as the incoming replay anchor. Focused coverage checks the incoming
  PLAY event, anchor, and initial loop state. Existing recordings with a
  missing event are not silently rewritten because their original start time
  is not stored. Verified: clean build, ctest 17/17, full `--selftest`,
  `git diff --check`, and a single-process restart.

- 2026-08-18 (codex): **Close Enough transition readiness; combined sampler /
  saved-loop bank.** Transition setup matching now has a persisted, default-off
  CLOSE ENOUGH checkbox and independently configurable BPM, volume, and EQ
  margins (defaults ±0.5 BPM / ±5% / ±5%). Discrete/identity/transport,
  loop, FX, filter, stem, and timing checks remain strict, and the status label
  identifies readiness accepted only by the relaxed margins. The separate
  SAVED LOOP layer is consolidated into SAMPLER / SAVED LOOPS using the FLX4's
  actual sampler bank; every press of a filled saved-loop pad jumps to its
  start and plays, retriggering an already-active loop like a one-shot hot cue.
  LOOP EXIT remains the explicit way to disengage it. Loop and sampler editing
  coexist in one context menu and their occupancy drives pad LEDs. Verified:
  clean build, ctest 17/17, full
  `--selftest`, and `git diff --check`.

- 2026-08-18 (codex): **Playing FROM transitions first; crossfader starts
  centered.** Library > Transitions now pins rows whose FROM track matches any
  currently playing deck above all other edges, while retaining the selected
  column/direction as the secondary sort. The priority refreshes as transport
  state changes. Fresh audio engines and the visible mixer now both start the
  crossfader at exact `0.5` (equal-power 50/50); explicit controller or
  transition setup state still overrides it normally. Verified: clean build,
  ctest 16/16 (including startup-center assertion), full `--selftest`, and
  `git diff --check`.

- 2026-08-18 (codex): **Compact button labels auto-shrink instead of crop.**
  New shared `FitPushButton`/`FitToolButton` painting preserves Qt/QSS button
  chrome, states, palettes, and menu arrows, while fitting the full visible
  label into the live content rectangle. Existing short labels retain their
  configured size; long and dynamic labels refit automatically. Applied across
  deck, pad/loop/FX/stem, transition, library, recording, and waveform zoom
  controls. A focused regression covers short-label non-shrink, long-label
  width/height fitting, and mnemonic ampersands. Verified: clean build, ctest
  16/16, full `--selftest`, and `git diff --check`.

- 2026-08-18 (codex): **Saved Loops, real scratch audio, Quantized IN/OUT,
  phase-only SYNC, and transition-edge loading.** A host-only SAVED LOOP pad
  layer captures, recalls/toggles, renames, replaces, and clears eight exact
  per-track loop slots; hot cues/loops merge atomically into the cache. FLX4
  touch note 0x36 and stacked-waveform drags now suspend normal transport and
  render signed forward/reverse PCM only while moving, restoring the prior
  play state on release. QUANT applies to manual IN/OUT; SYNC aligns beat phase
  once without changing tempo ratio/effective BPM. Clicking a transition edge
  loads both tracks with zero playing decks, only TO after a matching FROM with
  one, and refuses with an explanation when two play. Verified: clean build,
  ctest 15/15, full `--selftest`, `git diff --check`, and a single-process
  restart of the verified binary.

- 2026-08-18 (codex): **Host-authoritative FLX4 pad layers and tempo-scaled
  stacked waveforms.** The FLX4's private pad-bank latch can disagree with a
  virtual mode selected in Gravitino; MIDI output only changed LEDs. Incoming
  pads are now resolved through Gravitino's selected layer, while the reported
  hardware bank is retained solely to mirror logical pad lights into the bank
  the controller is displaying. Physical mode buttons still update the host
  immediately, and SHIFT deletes only when the host layer is HOT CUE. Stacked
  lanes now span equal playback time by multiplying source-window seconds by
  each deck's tempo ratio, so matched effective BPM produces matched beat
  spacing. Pointer seek/scratch uses the identical transform. Verified: build,
  ctest 15/15, full `--selftest`, and `git diff --check` pass.

- 2026-08-18 (codex): **FLX4 loops, Quantize, browser/load, scratching,
  programmable pad layers, LEDs, and persistent manual regrid integrated.**
  The physical IN/1/2X and OUT/2X controls resize an active loop contextually,
  while armed/completed loop regions render live in both waveforms. Per-deck
  persisted Quantize snaps hot-cue placement and jumps to playable whole
  beats. The center browser and LOAD buttons drive the visible library but
  refuse a playing deck with a temporary warning. Stacked-waveform drag and
  top-platter packets position-scratch; the jog rim remains a fine tempo nudge.
  Eight persisted/programmed virtual pad layers mirror FLX4 mode/pad LEDs, and
  SHIFT+HOT CUE deletes a cue. GRID menus set/nudge downbeats and correct BPM;
  edits update Deck's realtime grid and merge atomically into the cache. PAD FX,
  beat jump/loop, and hot cues execute now; sampler/keyboard/key-shift settings
  persist but await sampler/pitch DSP. Verified: clean build, ctest 15/15, full
  `--selftest`, `git diff --check`, direct visual layout inspection, and a
  single-process restart with the FLX4 connected.

- 2026-08-18 (codex): **Full FLX4 transition tutor + selectable dual-device
  audio.** Tutorial mode now opens a full, pulsing virtual DDJ-FLX4 surface,
  queues prompts in transition order, labels the physical deck/control/value,
  and accepts either physical MIDI or a click on the highlighted virtual
  control. Unsupported FLX4 gestures are shown in amber and warned before
  launch. New `.gvt` recordings persist the track beat behind each referenced
  hot-cue pad; Tutorial warns for missing, legacy-unverifiable, or position-
  mismatched pads and will not make a bad virtual cue fire. Settings > Audio
  Output lists CoreAudio devices and persists System Default, MacBook,
  Bluetooth, or FLX4 selection. Non-FLX4 master outputs now run alongside a
  second FLX4 stream: master goes to the selected speakers and a bounded SPSC
  monitor ring feeds only FLX4 phones 3/4; selecting FLX4 uses its combined
  four-channel path. PLAY now takes over an active CUE or hot-cue hold preview,
  so releasing the held cue keeps playback rolling; UI and MIDI PLAY toggling
  both distinguish that takeover from a stop request. Verified: build clean,
  ctest 10/10 (including cue/hot-cue takeover and saved hot-cue mapping), and
  full `--selftest` pass. Live visual inspection via the macOS accessibility
  tool was unavailable (the tool timed out); physical speaker/headphone
  confirmation is in progress.

- 2026-08-18 (codex): **DDJ-FLX4 headphone PFL routing implemented.** Selecting
  the FLX4 audio output opens its four-output CoreAudio device and writes master
  to 1/2 and headphones to 3/4. The official
  channel-CUE notes (`90/91 54`), master-CUE note (`96 63`), and 14-bit
  HEADPHONES MIX CC (`B6 0C/2C`) now drive a post-EQ/filter/FX, pre-fader PFL
  bus; channel CUE LEDs are host-mirrored. Master recording still receives only
  the master stereo bus. The user confirmed the separate
  "hot cue plays the other song" report was Serato playing in the background,
  not Gravitino; no hot-cue behavior was changed. Verified: clean build and
  no-op rebuild, ctest 9/9, full `--selftest`, and `git diff --check` all pass.
  The new build was restarted with the connected FLX4; physical headphone
  monitoring remains for the user to confirm by listening.

- 2026-08-18 (codex): **No duplicate audio engines / deck source layering.**
  GUI startup now holds a per-user process lock before opening CoreAudio, so a
  hidden older Gravitino process cannot keep playing underneath the visible
  window; a second launch explains that another window owns audio and exits.
  Added a concurrent offline deck-swap regression that proves `loadTrack()`
  drains an active render, stops/rewinds, and emits only the replacement PCM
  after returning. Verified: build clean, ctest 8/8 including the new stressed
  swap test (also repeated 20/20), full `--selftest`, and `git diff --check`
  all pass.

- 2026-08-17 (codex): **Safe deck loading + transition edge-list planner.**
  Library load buttons now track the selected row's readiness and each deck's
  live transport state: a playing deck's button is clearly disabled with an
  explanatory tooltip, and the load handler independently refuses replacement
  if invoked through another path. Disabled transition REC styling is more
  pronounced. A new searchable, sortable Library > Transitions tab lists every
  saved transition as a directed From track → To track edge with its name,
  BPM, beat length, and cue count, independent of the tracks currently loaded.
  Verified in the live UI at compact window size; build clean, ctest 7/7,
  full `--selftest`, and `git diff --check` all pass.

- 2026-08-17 (codex): **Hold-preview cues + deterministic transition pre-state.**
  Assigned hot cues now play while held and stop/return to their marker on
  release (unset pads still store). Crossfader checkpoint runs remain intact
  internally but the event table/waveform auto-labels show only start/end.
  Clicking the selected transition again deselects it and clears deck markers;
  a vertical splitter lets the library shrink so the event table can grow.
  New recordings persist a complete role-based snapshot for both decks and the
  mixer: positions/cues, tempo, faders/trim/EQ/filter, loops, FX, stems, and
  crossfader. Perform stops and reconstructs that state, arms, then rolls from
  the entry marker; Prime prepares/verifies the full state, rejects an entry
  already passed, and reasserts incoming transport at the actual boundary.
  Legacy partial snapshots remain supported. Verified: build clean, ctest 7/7,
  full `--selftest`, and a live compact-window UI inspection all pass.

- 2026-08-17 (codex): **Rotary audio controls no longer wrap.** Mixer trim,
  high/mid/low EQ, filter, and deck FX wet dials explicitly clamp at their
  limits instead of crossing the angular seam from minimum to maximum (or
  vice versa). Verified: build clean, ctest 7/7, and `--selftest` passes.

- 2026-08-17 (codex): **Transition workflow + cue navigation pass complete.**
  Assigned hot cues now stop and park at the marker instead of auto-playing,
  so beat-jump can be used to prepare before it. The transition panel disables
  actions that are invalid in the current state (including repeat REC and
  STOP & SAVE before any event), adds guarded rename/delete, a selected-file
  event-sequence table, persistent user cue labels, and labeled markers on both
  overview/detail waveforms. New recordings persist an `[initial]` outgoing
  setup snapshot (tempo, fader, trim, EQ, filter); the panel reports mismatches,
  provides MATCH SETUP, and Perform/Prime restores it at the anchor. Legacy
  files still get BPM matching and explicitly report that EQ was not stored.
  Verified: build clean, ctest 7/7 including hot-cue and temp-dir store CRUD
  regressions, GUI accessibility pass confirms compact panel/library layout,
  and `--selftest` passes.

- 2026-08-16 (orchestrator): **STEMS ROUND COMPLETE.** Engine half done by
  the orchestrator (codex-stems hung and was killed): Deck::attachStems with
  seamless publish / drained replace, stem-aware render sampling (untouched
  master when all levels = 1), applyEvent stem cases. Verified: selftest stem
  section (full/muted/solo RMS), live pad toggles, and a live-recorded .gvt
  containing stem_vocals/stem_drums cuts. Recorder now snaps value jumps
  > 0.45 as Step so toggles never fade on replay. Remaining parity backlog:
  sampler pads, 4-deck, smart crates/iTunes import, pitch readouts.

- 2026-08-16 (claude-stems): **Stem separation pipeline + stem pads UI.**
  New `src/analysis/StemSeparator.{h,cpp}` (gvtcore): GUI-thread QObject that
  runs the demucs CLI (`/Users/fish/.local/bin/demucs -n htdemucs -d mps`)
  via QProcess — FIFO queue, one process at a time, no timeout (minutes per
  track), tqdm "NN%" stderr lines forwarded as `progress(fingerprint,
  stage)`; duplicate requests for an in-flight fingerprint just wait. Output
  wavs (demucs `other` = our `melody`) are moved from a temp dir into the
  per-track cache `~/.gravitino/stems/<fp-hex>/{vocals,other,bass,drums}.wav`
  on success; cached tracks skip demucs entirely (`hasCached`). Decode runs
  on QtConcurrent: miniaudio `ma_decoder` at s16/2ch/48k (resamples the
  44.1k wavs), each stem padded/truncated to the track's frameCount,
  delivered as `stemsReady(fingerprint, StemSetPtr)` on the GUI thread;
  demucs missing/nonzero exit → `stemsFailed` with the stderr tail.
  DeckWidget gained a STEMS row below FX: state machine Idle ([STEMS]
  request button; pads checked+disabled) → InProgress (stage/percent label)
  → Ready (pads enabled); pads [VOCAL #38c9b8][MELODY #e8a13a][BASS #7a5ae8]
  [DRUMS #e05a8a] are checkable, dispatch `{deck, StemX, 1/0}` Origin::Ui on
  toggle, and mirror the deck stem atomics at 30 Hz under QSignalBlocker.
  MainWindow matches every StemSeparator signal against each deck's CURRENT
  track fingerprint (track swapped mid-separation → result dropped for that
  deck, cache keeps it), calls `Deck::attachStems` on match, shows failures
  in the status bar, resets the row on track load, and auto-requests the
  cheap decode-only path when `hasCached()` hits. main.cpp constructs the
  separator and passes it to MainWindow (new trailing ctor param, default
  nullptr = feature inert). docs/TRANSITION_FORMAT.md: `stem_*` rows added
  with graceful-replay-without-stems note. Verified: all 4 touched TUs
  compile -Wall -Wextra clean; standalone cache/decode proof (cache seeded
  from the orchestrator's pre-separated Demo Track 1 wavs, fp
  912f445668f4ccba): "test_stemsep OK" — 4 stems, each 8276846 frames ==
  track frameCount, rms vocals .0099 / melody .0376 / bass .1955 / drums
  .1567; duplicate-request no-op covered. Full gravitino link still blocked
  on peer `Deck::attachStems` (codex-stems-audio, in flight) — everything
  else links; retry `ninja -C build-stemsui` once it lands.
- 2026-08-16 (codex-fx): **Per-deck RT-safe FX insert + DDJ-FLX4 Beat FX
  mapping complete.** `Deck::render` now runs FX after the DJ filter and before
  the channel fader. New preallocated `DeckFx` provides: stereo 0.5-feedback
  beat/BPM-timed echo (1 ms..2 s, 2 s x 48 kHz ring per deck), small stereo
  Schroeder reverb (four detuned ~29.7/37.1/41.1/43.7 ms feedback combs into
  5/1.7 ms allpasses), and beat-period stereo flanger (0.5..8 ms, feedback
  0.6). Wet uses a smoothed equal-power crossfade. Disengaging mutes only the
  effect input and restores unity dry while the stored tail decays; stopped
  decks continue tail-only zero-input renders without advancing position, then
  return to hard bypass. A render gate extends the existing track-swap drain
  handshake to tail-only callbacks. `AudioEngine::applyEvent` clamps/stores all
  four pinned Fx controls. FLX4 shared Beat FX controls map from the published
  messages: assign notes target deck A/B (both until the controller first
  reports assignment), SELECT cycles echo/reverb/flanger, BEAT </> halves or
  doubles 0.25..4 beats, 14-bit LEVEL/DEPTH sets wet, ON/OFF toggles each
  assigned deck against its atomic state, and `94/95 47` drives the ON LED.
  Verified all requested objects and the full link warning-clean with
  `-Wall -Wextra`; ctest 5/5 and `--selftest` pass; raw MIDI parser/LED proof
  passed. Standalone real-track echo proof (Demo Track 1,
  engaged 2 s at wet 0.6, then off + transport stop) tail RMS per 0.25 s:
  `0.39826874, 0.19868438, 0.09976300, 0.04935670, 0.02389289, 0.01145023,
  0.00551588, 0.00254754` (asserted non-silent through 0.5 s and final <10% of
  initial). Touched only assigned audio/MIDI files, CMake add-only, and STATUS.

- 2026-08-15 (claude-lib4): **Per-deck FX strip UI + Serato-style library
  crates sidebar + History tab.** DeckWidget gains a compact ~20 px FX row
  below the loop/jump row: FX [ECHO|REVERB|FLANGER] QComboBox (dispatches
  FxType index on activation), checkable ON button (FxOn 1/0 on toggled,
  deck-accent when engaged), 20 px WET dial (FxWet 0..1), and BEATS
  [<][label][>] halving/doubling the deck's fxBeats within 0.25..4
  (dispatches FxBeats with the new value; label shows "1/4".."4"). All
  Origin::Ui through the bus; the 30 Hz refresh mirrors fxType/fxOn/fxWet/
  fxBeats atomics under QSignalBlocker (syncFxControls, restyle only on
  change). LibraryWidget restructured: left crate sidebar in a collapsible
  QSplitter (~170 px start, min 90) — "All Tracks (N)" plus one crate per
  immediate subdirectory (recursive track counts) of the crate ROOT, which
  is derived as the deepest common directory of all pathAt() values (so no
  TrackLibrary change; tracks sitting directly in the root appear only
  under All Tracks); rebuilds on modelReset/rowsInserted/rowsRemoved,
  preserving the selected crate. Selecting a crate path-prefix-filters the
  table via the new CrateFilterProxy (QSortFilterProxyModel: crate prefix
  AND title/artist search compose; uses begin/endFilterChange — Qt >= 6.10).
  Right-aligned segmented [Library][History] tabs sit in the chrome row
  above the table and switch a QStackedWidget; the History page is a
  QTableView over HistoryModel (in LibraryWidget.cpp, newest first;
  columns Loaded/Title/Artist/BPM/Key/Deck) fed by new gvt::History
  (src/library/History.{h,cpp}, added to gvtcore in CMakeLists —
  add-only). History persists JSON-lines at ~/.gravitino/history.jsonl
  (one compact object per line: startedAt ISO-8601 local, deck 0/1, title,
  artist, bpm, key; appended on each load, last 500 loaded on start,
  malformed lines skipped). MainWindow constructs History as a child and
  logs from notifyTrackLoaded (covers both library loads and --autoload;
  main.cpp untouched); LibraryWidget ctor gained `History* history =
  nullptr` before `parent` — when null the History tab is hidden (old
  callers compile unchanged). Verified: full build + link warning-clean in
  build-lib4, ctest 5/5, GUI launch screenshot shows FX rows / sidebar /
  tabs, --autoload writes two history lines end-to-end. `--selftest` still
  shows the pre-existing concurrent "player STILL ACTIVE" failure (no
  src/ui or library dependency). Touched only src/ui/*, new
  src/library/History.{h,cpp}, CMakeLists (add-only), this file.

- 2026-08-15 (codex-audio3): **Loops, beat jump, DJ filter, master tap, and
  FLX4 controls implemented in the engine.** Auto loops floor-snap to the
  current native-grid beat (1/8..64 beats); manual IN/OUT snap to 1/8 beat;
  active loops wrap per rendered frame under tempo resampling; half/double use
  native track BPM. Beat jump rounds the current grid beat before applying the
  signed offset and preserves play state. External seeks outside an active
  loop deactivate it but retain its bounds. The post-EQ bipolar filter is a
  second-order log-swept LPF/HPF with a 0.47..0.53 true-bypass dead-zone.
  MasterRecorder is fed once per completed mix buffer after soft clipping.
  FLX4 loop-section notes, Beat Jump pads, channel filter CCs, and active-loop
  LEDs are mapped below.

- 2026-08-15 (claude-ui3): **Loops/beat-jump UI, filter knobs, colored
  overview, key display, master-record button.** DeckWidget gains a compact
  single-row loop/beat-jump section below the hot cues (LOOP [1/2][1][2][4][8]
  auto · [IN][OUT][EXIT] · [<½][2×>] · JUMP [◀8][◀4][◀1][1▶][4▶][8▶]); all
  fire on pressed() via bus->dispatch(Origin::Ui) using
  LoopAuto/LoopIn/LoopOut/LoopExit/LoopHalve/LoopDouble/BeatJump. The 30 Hz
  refresh highlights (deck-accent) the matching auto-loop length button
  (beats ≈ (end−start)·bpm/60, ±20% match) plus IN (pending start set) and
  OUT (loop active). LOOP IN now immediately draws a labeled dashed marker;
  before OUT, its accent shading grows to the live playhead. The completed
  loop region [loopStartSec,loopEndSec] remains shaded in BOTH the deck
  overview and the DetailWaveformView lanes while playback advances/wraps;
  the detail view's dirty check now watches the loop atomics so edits
  repaint while paused. Deck overview waveform is now band-colored from
  overviewLow/Mid/High (Theme.h waveLow/Mid/HighColor, unplayed part drawn
  darker(190); gray/accent fallback when band vectors are empty). MixerWidget
  strips gain a FILTER QDial after LOW (0..1, starts 0.5) dispatching
  ControlId::Filter, mirrored from the bus under QSignalBlocker like the
  other knobs; caption turns cyan <0.47 (LPF) / orange >0.53 (HPF) / gray at
  center; double-click re-centers to 0.5 (event filter — the reset
  dispatches like a user turn). Deck info line shows TrackData::camelotKey
  before BPM ("8A · BPM 128.00 → 128.00"), re-checked each refresh tick so
  async key analysis appears when ready. MainWindow now takes an ADDITIONAL
  `MasterRecorder* rec = nullptr` parameter (before `parent`; existing
  callers compile unchanged): when non-null, a "● REC MASTER" toggle button
  sits on the status-bar LEFT — click starts rec->start("", &err) (error
  shown in the status bar) / stops; state follows recordingChanged (red
  button, text becomes "● MM:SS" elapsed via a 1 s timer using
  recordedSec()); when rec == nullptr the button is never created.
  Orchestrator: pass the recorder as the 8th MainWindow ctor arg and set
  engine->masterTap. Verified: full build + link clean in build-ui3, all UI
  TUs warning-clean; `--selftest` still shows the pre-existing concurrent
  "player STILL ACTIVE" failure (no src/ui dependency). Only src/ui/* +
  this file touched.

- 2026-08-15 (claude-ui2): **UI restructured toward Serato DJ Pro parity.**
  New layout (top to bottom): Row 1 = Deck A | Deck B panels at exactly 1:1
  stretch (no center mixer column); each deck has a compact 44 px overview
  waveform (click-to-seek, slot-colored hotcue flags, cue-point notch,
  orange "T" transition-entry marker), title/artist/BPM→effective/elapsed-
  remaining info lines, PLAY/CUE/SYNC transport, 2x4 square hot-cue pads,
  and a vertical tempo slider on the OUTER edge (left for A, right for B).
  Row 2 = new full-width `DetailWaveformView` (src/ui/DetailWaveformView.*,
  added to CMakeLists gravitino sources): two 72 px scrolling zoomed lanes
  (A over B), fixed center playhead, band-colored bars from
  overviewLow/Mid/High (#e0554d/#54c17a/#5a8fe8, low in back; gray
  overviewPeaks fallback), per-beat grid ticks (strong every 4), hot-cue
  flags, cue point, transition-entry marker, lane-click seek, wheel/± zoom
  4..30 s (default 8 s), ~30 Hz repaint while playing. Row 3 = compact
  horizontal MixerWidget (≤110 px: inline TRIM/HI/MID/LOW knobs + 64 px
  fader per channel, 200 px center crossfader) side by side with the
  TransitionPanel. Row 4 = library. Semantics: hot-cue pads and CUE now
  dispatch on pressed() with value 1.0 and released() with 0.0 (engine owns
  hold-to-preview); PLAY stays a checkable toggled() wire; all actions
  still flow through the bus with the QSignalBlocker mirror pattern;
  right-/shift-click still clears a hotcue. New public slot
  `MainWindow::setTransitionEntryMarker(int deck, double sec)` (sec<0 =
  clear) relays to both deck overviews and the detail view — orchestrator:
  call this from the entry-point logic. TransitionPanel.cpp untouched.
  Verified: full build clean, all 4 UI TUs warning-clean (-Wall -Wextra),
  GUI launches. NOTE: `--selftest` currently fails ("player STILL ACTIVE")
  on the fresh build but passes on the pre-existing binary; selftest has
  zero src/ui dependency, so this is the concurrent audio cue-semantics
  work in flight, not the UI restructure.

- 2026-08-15 ~05:00: **MVP complete and verified end-to-end.** All modules
  implemented, app builds/links clean, 4/4 unit tests pass, `--selftest` green
  (decode ▸ BPM ▸ .gvt parse/serialize ▸ offline transition render ▸ recorder
  round-trip). Live GUI verified by screenshot + accessibility automation:
  tracks load with waveforms, decks play on the real output device, a recorded
  transition PERFORMs live (deck B auto-starts, crossfader glides), and
  TUTORIAL mode overlays beat-countdown prompts. FLX4 mapping is implemented
  but NOT yet verified against hardware (controller was unplugged all night).
  A sample transition is installed at ~/Music/Gravitino/Transitions/demo-blend.gvt.
- 2026-08-15 (claude-transitions): transitions module implemented. .gvt
  parse/serialize round-trips losslessly and re-emits the exact aligned style
  of the spec example; recorder coalesces (<0.05 beat) + thins linear runs;
  player is a 5 ms beat-clock scheduler with linear/scurve glides, ToDeck
  play-seek-to-anchor, and Tutorial prompt/score mode. tests/test_gvt.cpp and
  tests/test_player.cpp pass (verified standalone against QtCore; full ctest
  link still waits on the other modules). Notes:
  - gvt::matchTrack() is NOT in GvtFormat.cpp — it belongs to
    library/TransitionStore.cpp (claude-analysis).
  - Tutorial mode selection: the pinned TransitionEngine.h has no setter, so
    call gvt::transitionPlayerSetMode(player, PlayerMode::Tutorial) from
    src/transitions/TransitionPlayerExt.h BEFORE arm() (static side-table
    inside TransitionPlayer.cpp; default Perform).
  - TransitionEngine.h has no same-named .cpp so AUTOMOC skips it; its moc is
    pulled in via `#include "moc_TransitionEngine.cpp"` at the bottom of
    TransitionRecorder.cpp, and both Impl structs live in the internal header
    src/transitions/TransitionImpls.h so that moc TU sees complete types.
  - Pure glide/schedule math is header-only in src/transitions/PlayerMath.h
    (used by tests without linking the audio engine).
  - extraMeta convention: unknown [meta] keys stored as-is; unknown keys from
    other sections stored as "<section>.<key>" and re-emitted in place.

## Build & test quickstart

```sh
cmake -B build -G Ninja && cmake --build build && ctest --test-dir build
./build/gravitino --selftest   # offline render check, writes selftest_out.wav
./build/gravitino              # GUI
```

Test tracks: `~/Music/PioneerDJ/Demo Tracks/Demo Track {1,2}.mp3`.
FLX4 may or may not be plugged in — MidiEngine must never crash without it.

## Module ownership / progress

| Module (files) | Owner | State |
|---|---|---|
| control/ControlBus.* | orchestrator | DONE |
| audio/{AudioEngine,Deck,Eq}.cpp | codex-audio | DONE |
| analysis/{TrackData,BeatAnalyzer}.cpp, library/*.cpp | claude-analysis | DONE — decode/tags/fingerprint/beatgrid + library model/cache + TransitionStore (incl. gvt::matchTrack). Demo Track 1 → 128.0 BPM, Demo Track 2 → 120.0 BPM. tests/test_beats.cpp + tests/test_fingerprint.cpp pass standalone; ctest link pending peers' objects. 2026-08-15 (claude-analysis2): added Serato-style band waveform data — `TrackData::overviewLow/Mid/High` (per-512-frame-bin peak abs of one-pole-filtered mono: low <200 Hz, mid 200–2000, high >2000; all three normalized by one shared global max, always sized like overviewPeaks, silent→zeros/no NaN). Computed in loadAndAnalyzeTrack and recomputed from PCM on library cache hits via `detail::computeBandOverviews` (AnalysisInternal.h) — NOT stored in the JSON cache, cache format unchanged. Verified: TrackData.cpp.o + TrackLibrary.cpp.o compile warning-clean; standalone probe on Demo Track 1 prints 16166 bins per band, non-zero, sizes equal to overviewPeaks. 2026-08-15 (claude-key): musical key detection added — new src/analysis/KeyAnalyzer.{h,cpp} (`gvt::analyzeKey`: mono downmix, 4x decimate to 12 kHz, Hann+Goertzel chromagram C3..B6 with log compression + per-frame L1 norm over first 120 s, Krumhansl-Schmuckler major/minor correlation, Camelot mapping; ~0.4 s/track; empty fields if corr < 0.5 or degenerate). loadAndAnalyzeTrack fills `TrackData::camelotKey/keyName`; TrackLibrary caches both in the JSON and treats a missing "camelotKey" field as a cache MISS (pre-feature entries re-analyze once); model gained a Key column between BPM and Duration (shows camelotKey, right-aligned). KeyAnalyzer.cpp added to gvtcore in CMakeLists. Verified: all 4 TUs compile warning-clean (-Wall -Wextra); standalone probe detects — Can't Stop the Feeling: 8B/C (matches known C major), Demo Track 1: 7B/F, Demo Track 2: 4A/Fm, Pink Venom: 12B/E (published key is 1A/G#m — detector picks the neighboring E major, which shares 6 of 7 scale tones; known limitation). |
| transitions/{GvtFormat,TransitionRecorder,TransitionPlayer}.cpp, tests | claude-transitions | DONE |
| midi/{MidiEngine,Flx4Mapping}.cpp | codex-midi | DONE |
| ui/*.cpp, app/*, library/History.* | claude-ui / claude-ui2 / claude-ui3 / claude-lib4 | DONE — 2026-08-15 (claude-lib4): per-deck FX strip, crate sidebar + Library/History tabs, gvt::History JSONL log (see Current state above). 2026-08-15 (claude-ui3): loop/beat-jump row, loop-region shading (overview + detail lanes), FILTER knobs, band-colored deck overview, camelot key in the info line, MainWindow MasterRecorder* param + status-bar "● REC MASTER" button (see Current state above). Serato-parity restructure 2026-08-15 (see Current state above): equal deck halves + outer tempo sliders, new DetailWaveformView center lanes, horizontal mixer strip, press/release Cue + hot-cue dispatch, MainWindow::setTransitionEntryMarker. Original notes:  ui/{MainWindow,DeckWidget,MixerWidget,LibraryWidget,TransitionPanel,Theme}.h+cpp, app/main.cpp, app/SelfTest.h (declares `gvt::runSelfTest`; SelfTest.cpp is the orchestrator's). All 6 TUs + moc outputs compile warning-clean (-Wall -Wextra). Notes: (1) pinned TrackLibrary.h/TransitionEngine.h pImpl classes (TransitionStore/Recorder/Player) declare no destructor, so any TU destroying them fails to compile — main.cpp heap-allocates them with process lifetime as a workaround; header owners should add declared dtors (moc/mocs_compilation may hit the same issue). (2) `gvt::transitionPlayerSetMode` doesn't exist and `arm()` has no PlayerMode arg, so the TUTORIAL button is disabled ("coming soon"); tutorialPrompt/tutorialScored signals are wired (banner + accuracy toasts) and light up once the player emits them. (3) Hotcue clear writes `track->hotCues[i] = -1` directly (no Deck clear API). (4) UI mirrors Play state by polling `deck.playing` at 30 Hz; continuous controls mirror via bus events with QSignalBlocker. |
| integration/selftest | orchestrator | DONE — see Verification below |
| analysis/StemSeparator.*, ui stems row (DeckWidget/MainWindow additions), main.cpp wiring | claude-stems | DONE 2026-08-16 — demucs pipeline + cache + decode + stem pads UI (see Current state above). Awaiting peer Deck::attachStems for the full link. |
| audio/MasterRecorder.cpp (+ pinned .h), tests/test_masterrec.cpp | claude-recmaster | DONE 2026-08-15 — master WAV recorder: feed() is audio-thread lock-free (SPSC ring, 2^18 floats ≈ 2.7 s, atomic head/tail acq/rel; full ring drops the whole chunk + atomic counter, qWarning once on stop). Worker std::thread drains every 10 ms → 16-bit LE PCM; start("") resolves ~/Music/Gravitino/Recordings/gravitino-YYYYMMDD-HHMMSS.wav (dirs created), placeholder 44-byte header (16-bit/2ch/48k) patched with RIFF/data sizes on stop(). stop() clears the atomic 'active' gate BEFORE joining, so concurrent feed() at worst writes into the still-allocated ring. recordedSec() from atomic frame counter; recordingChanged(bool,path) emitted on start/stop; dtor stops cleanly. Added to gvtcore in CMakeLists (add-only). Verified: MasterRecorder.cpp.o compiles clean in build-rec; test_masterrec built standalone (MasterRecorder.cpp + moc + QtCore, -Wall -Wextra clean) and passes: "test_masterrec OK: 2.000 s recorded, 384000 data bytes, peak 16384" (2 s of 440 Hz sine, header validated 16-bit/2ch/48k, data size exact, 0 drops). ctest picks it up via the tests glob once peers' objects link. NOT yet wired into AudioEngine/UI — orchestrator: call feed() from the master render output after the limiter. |

### DDJ-FLX4 MIDI messages mapped

`hh` is velocity, `mm` is the 7-bit MSB, and `ll` is the 7-bit LSB.
The FLX4 sends each 14-bit control MSB first, then LSB; Gravitino dispatches
the completed value on receipt of the LSB. Deck A/B below are ControlBus deck
0/1 respectively.

| Control | Deck | MIDI input (hex) | ControlBus mapping / MIDI LED output |
|---|---:|---|---|
| PLAY/PAUSE | A / B | `90 0B hh` / `91 0B hh` | Nonzero NOTE ON toggles `Play`/`Stop`; velocity-zero NOTE ON and NOTE OFF are ignored; LED `90 0B 7F/00` / `91 0B 7F/00` |
| Deck CUE | A / B | `90 0C hh` / `91 0C hh` | Nonzero NOTE ON → `Cue=1`; velocity-zero NOTE ON or `80/81 0C hh` NOTE OFF → `Cue=0`; LED is on while `cuePointSec >= 0` |
| BEAT SYNC | A / B | `90 58 hh` / `91 58 hh` | Nonzero press → `TempoSync` |
| Hot-cue pads 1–8 (HOT CUE mode) | A | `97 00..07 hh` | Nonzero NOTE ON → `HotCue1..8=1`; velocity-zero NOTE ON or NOTE OFF → `HotCue1..8=0`; LED `97 00..07 7F/00` |
| Hot-cue pads 1–8 (HOT CUE mode) | B | `99 00..07 hh` | Nonzero NOTE ON → `HotCue1..8=1`; velocity-zero NOTE ON or NOTE OFF → `HotCue1..8=0`; LED `99 00..07 7F/00` |
| TEMPO slider, 14-bit | A / B | `B0/B1 00 mm`, then `B0/B1 20 ll` | Raw `0000`/`2000`/`3FFF` → ratio `0.92`/`1.00`/`1.08`; physical `+`/down/toward-user end is faster |
| Channel fader, 14-bit | A / B | `B0/B1 13 mm`, then `B0/B1 33 ll` | `Fader = raw / 3FFF` |
| TRIM, 14-bit | A / B | `B0/B1 04 mm`, then `B0/B1 24 ll` | `Trim = raw / 3FFF` |
| EQ HI, 14-bit | A / B | `B0/B1 07 mm`, then `B0/B1 27 ll` | `EqHigh = raw / 3FFF` |
| EQ MID, 14-bit | A / B | `B0/B1 0B mm`, then `B0/B1 2B ll` | `EqMid = raw / 3FFF` |
| EQ LOW, 14-bit | A / B | `B0/B1 0F mm`, then `B0/B1 2F ll` | `EqLow = raw / 3FFF` |
| FILTER, 14-bit | A | `B6 17 mm`, then `B6 37 ll` | `Filter = raw / 3FFF`; center `2000` is bypass, left is LPF, right is HPF |
| FILTER, 14-bit | B | `B6 18 mm`, then `B6 38 ll` | `Filter = raw / 3FFF`; center `2000` is bypass, left is LPF, right is HPF |
| Crossfader, 14-bit | Global | `B6 1F mm`, then `B6 3F ll` | `Crossfader = raw / 3FFF`; `0000` = full left/deck A, `3FFF` = full right/deck B |
| Jog side / platter (vinyl on / vinyl off) | A / B | `B0/B1 21/22/23 vv` | `Jog = signed(vv - 40)` ticks; `41` = +1 clockwise, `3F` = -1 counterclockwise, `40` ignored; all modes nudge for MVP |
| LOOP IN / 1/2X | A / B | `90/91 10 hh` | Nonzero press → `LoopIn` when inactive, `LoopHalve` when active; active-loop LED output `90/91 10 7F/00` |
| LOOP OUT / 2X | A / B | `90/91 11 hh` | Nonzero press → `LoopOut` when inactive, `LoopDouble` when active; active-loop LED output `90/91 11 7F/00` |
| 4 BEAT / EXIT | A / B | `90/91 4D hh` | Nonzero press → `LoopAuto=4.0` when inactive, `LoopExit` when active; LED `90/91 4D 7F/00` |
| SHIFT + 4 BEAT / EXIT | A / B | `90/91 50 hh` | Nonzero press → `LoopExit`; modifier-state LED mirrors active state |
| CUE/LOOP CALL left / right | A / B | `90/91 51 hh` / `90/91 53 hh` | Nonzero press → `LoopHalve` / `LoopDouble` |
| SHIFT + LOOP IN / OUT aliases | A / B | `90/91 4C hh` / `90/91 4E hh` | Nonzero press → `LoopHalve` / `LoopDouble`; modifier-state LEDs mirror active state |
| Beat-jump pads 1–8 (BEAT JUMP mode) | A / B | `97/99 20..27 hh` | Nonzero presses → `BeatJump=-1,+1,-2,+2,-4,+4,-8,+8`; releases ignored |
| BEAT FX channel assign | A / B | `94 10 hh` / `95 11 hh` | ON/OFF assignment state selects which deck(s) receive the shared Beat FX controls; before the first assignment report, controls target both decks |
| BEAT FX SELECT / SHIFT+SELECT | Assigned | `94 63 hh` / `94 64 hh` | Nonzero press cycles `FxType` next / previous modulo echo, reverb, flanger |
| BEAT FX BEAT left / right | Assigned | `94 4A hh` / `94 4B hh` | Nonzero press dispatches current `FxBeats * 0.5` / `* 2.0`, clamped to 0.25..4 |
| BEAT FX LEVEL/DEPTH, 14-bit | Assigned | `B4 02 mm`, then `B4 22 ll` | `FxWet = raw / 3FFF` for every assigned deck |
| BEAT FX ON/OFF | Assigned | `94/95 47 hh` | Nonzero press reads each assigned deck's `fxOn` atomic and dispatches the inverse; LED output `94 47 7F/00` for A and `95 47 7F/00` for B |

PLAY and BEAT SYNC releases remain press-only and are ignored. CUE and hot-cue
releases are dispatched so hold-preview and future pad-release behavior reach
the deck. Play/cue/hot-cue LED state is sent for non-MIDI-origin bus events;
loop LEDs also update after MIDI-origin state changes because the combined
4 BEAT/EXIT action is host-resolved. Cached play, cue-point, loop-active, and
hot-cue state is reconciled against the engine and restored on output reconnect.
FX ON state is likewise reconciled and restored using the assignment-specific
Beat FX LED messages.

### Per-deck FX semantics

- Insert order is trim → EQ → DJ filter → FX → channel fader. Master
  crossfader/limiter remain downstream in `AudioEngine`.
- Echo delay is `fxBeats * 60 / effectiveBpm`, recomputed per render chunk and
  smoothed when tempo or beats changes. Reverb uses beats only as a stored UI/
  transition parameter; flanger LFO period is `fxBeats * 4` beats.
- `fxWet` is a smoothed equal-power dry/wet crossfade while engaged. On
  disengage, effect input becomes zero immediately, dry returns smoothly to
  unity, and echo/reverb/flanger state continues until its energy is silent.
- FX type changes clear all effect state. All delay storage is fixed-size in
  `Deck::Impl`; `render()` performs no allocation or locking.

### Transport semantics

- Loading a track stops it, rewinds it, and initializes the deck cue point to
  `firstBeatSec`.
- CUE while playing stops and returns to the deck cue point (falling back to
  `firstBeatSec` only if no cue is set). While paused, CUE within 50 ms of the
  cue point previews for as long as the button is held, returning on release;
  pressing CUE elsewhere stores the current position without starting playback.
- Pressing an unset hot cue stores the current position. Pressing a set hot cue
  jumps there and plays while held. Releasing stops and returns to that marker.

## Known decisions & gotchas

- Engine sample rate fixed at 48 kHz (`kSampleRate`); all decode resamples to it.
- Audio track replacement uses a stop-and-drain swap; the callback uses only
  atomics, fixed 256-frame scratch buffers, and allocation-free DSP.
- Deck DSP uses selectable linear/vinyl tempo resampling or Signalsmith Stretch
  key lock, RBJ three-band EQ, a post-filter per-deck FX insert, equal-power
  master crossfade, and a shared realtime/offline `tanh` soft-clip mix path.
- Beatgrid is fixed-tempo (bpm + firstBeatSec) — fine for the demo tracks.
- ControlBus dispatch is synchronous, GUI thread only. MIDI thread must post
  via QMetaObject::invokeMethod(..., Qt::QueuedConnection).
- Audio-thread params are std::atomic on Deck/AudioEngine — no locks in render.
- .gvt parsers skip unknown controls with warnings, never hard-fail.
- Qt is keg-only at /opt/homebrew/opt/qt (CMAKE_PREFIX_PATH already set in
  CMakeLists.txt).

## Verification summary (2026-08-15)

- `ctest`: test_beats, test_fingerprint, test_gvt, test_player — all pass.
- `./build/gravitino --selftest`: BPMs 127.99/119.98 on the demo tracks,
  scripted 16-beat blend renders with sane RMS/no NaN, recorder captures 5/5
  events and round-trips through a .gvt file.
- Live: PLAY/PERFORM/TUTORIAL exercised via accessibility automation.
- BPM sanity on real pop: Pink Venom 90.03, Can't Stop The Feeling 113.00.

## Integration decisions added after the parallel phase

- Checkable buttons wire `toggled` (not `clicked`) so programmatic/AX toggles
  dispatch too; `refresh()` mirrors engine state under QSignalBlocker.
- PERFORM/TUTORIAL auto-start the from-deck if stopped.
- Recorder retains six-decimal timing/BPM/tempo precision; normalized
  fader/EQ-style values remain quantized to their actual 0.001 UI resolution.
- BPM octave preference window is 80..160 (threshold 0.65× best score).
- Library scan is fully recursive under the chosen folder, hidden dirs skipped.
- Dev flags: `--selftest`, `--autoload [substrA substrB]` (loads matching
  library tracks onto decks once analyzed; defaults to the Pioneer demo pair).

## Morning checklist (FLX4 hardware bring-up)

1. Plug in the DDJ-FLX4, launch `./build/gravitino` — status bar should flip
   to "DDJ-FLX4 connected" within ~2 s (hot-plug poll).
2. Check: play/cue per deck, faders/EQ/trim, crossfader, tempo sliders
   (polarity!), pads = hot cues, SYNC, jog nudge, LED echo on play/pads.
3. Mapping table (message-level) is in the MIDI section below; fix constants
   in src/midi/Flx4Mapping.cpp if any control is off.

## Adversarial review (2026-08-15, Claude + Codex independently)

Both reviewers converged on the same top defects; all fixed and re-verified
(ctest 4/4, --selftest green, realtime repro of the hang now passes):

- FIXED: TransitionPlayer froze forever when the from-deck stopped
  mid-transition (beat clock had no wall-clock fallback; confirmed by repro).
- FIXED: crossfader recorded in physical space broke B→A replays — .gvt
  xfader values are now ROLE space (0 = outgoing, 1 = incoming), mirrored on
  record/replay/glide-start when fromDeck == 1.
- FIXED: Deck track-swap handshake was Dekker's pattern with acq/rel only —
  added seq_cst fences (loadTrack/render/~Deck) to close a PCM use-after-free.
- FIXED: recorder's rolling coalescing window could swallow a slow continuous
  gesture into one snap — now fixed 0.05-beat buckets, negative deltas kept.
- FIXED: jog ticks were recorded as absolute glides (replayed as a stuck
  pitch bend) — jog is no longer recorded.
- FIXED: play-after-end-of-track did nothing (position never rewound).
- FIXED: TempoSync could store a ratio outside the range render() honors.
- FIXED: FLX4 play LED / play-toggle desync after deck self-stop at EOF —
  MidiEngine now reconciles cached transport state against the engine at
  250 ms and toggles against engine truth; RtMidi objects are destroyed
  first in ~Impl so late CoreMIDI callbacks can't touch freed members.
- FIXED: recorder captured the TO-deck anchor late if that deck was already
  playing at record start; TransitionPlayer mode side-table now erased on
  destruction (heap-reuse could inherit Tutorial mode).
- Deferred (documented): fast unplug/replug with identical port name isn't
  re-opened until the next state change (endpoint identity, not name, is the
  right key); full drain-counter handshake for MIDI teardown; EQ "kill" is
  -26 dB not -inf (ARCHITECTURE.md wording).

## Serato-parity roadmap (user goal: match Serato DJ Pro)

Round 2 (2026-08-15 afternoon) DONE: 50/50 deck halves with mirrored outer
tempo sliders, full-width stacked zoomed band-colored waveforms (fixed center
playhead, wheel/buttons zoom 4–30 s), horizontal mixer strip, Serato cue
semantics (set/return/hold-preview), hot cues fire on press with engine-side
set/jump, FLX4 note-off releases, transition ENTRY POINT: PERFORM/TUTORIAL
seek to the recorded anchor beat, new ⚡ PRIME arms loop-style firing when
playback crosses the anchor, orange "T" markers on all waveforms.

Round 4 (2026-08-16) DONE: per-deck FX insert (beat-synced ECHO with
ring-out tail, Schroeder REVERB, FLANGER; post-filter pre-fader; fully
recordable into .gvt via fx_* controls), FX strip UI per deck, FLX4 BEAT FX
mapping, library crate sidebar (one crate per music subfolder), [Library]
[History] tabs with persistent play log (~/.gravitino/history.jsonl), and a
deterministic selftest (the old "player STILL ACTIVE" flake was the offline
renderer outrunning the player's wall-clock finish window).

Next parity targets (not started): sampler pads, pitch-fader value
readouts, 4-deck mode, iTunes import, playlist editing (crates are
folder-derived; create/rename/move now supported). DONE since: loops, beat jump, FX
section (engine + per-deck UI strip), colored overview waveforms, key
detection/display, master recording, folder-crate sidebar, history panel.

## TODO backlog (post-MVP)

- Fill the deck dead space (below hot cues) with loop / FX / beat-jump
  sections as we chase Serato feature parity — the layout was deliberately
  densified (11px base font, compact pads/knobs) to leave room for this.
- Variable beatgrids, WAV/FLAC/AAC, transition
  marketplace/sharing UI, Windows/Linux builds, .app bundling + macdeployqt.

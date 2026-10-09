# Portrait transition videos and optional TikTok publishing

The reusable personal workflow is saved outside the chat as the Codex skill:

`/Users/fish/.codex/skills/gravitino-transition-videos/SKILL.md`

Invoke it as `$gravitino-transition-videos`, or read that file and its relevant
references when resuming on this machine. Its rendering guide covers source
matching, read-only exports, quality checks, and source-hash verification. Its
publishing guide covers current-task authorization, captions, duplicate checks,
Buffer operation, and recoverable publication receipts. Private account/batch
context remains in the personal skill, not this repository.

## Export entry points

Library → Transitions → right-click → **Export portrait video…** opens the GUI.
The CLI equivalent is:

```sh
QT_QPA_PLATFORM=offscreen ./build/gravitino \
  --render-transition-video /absolute/path/to/selected.transition \
  --output /absolute/path/to/new-portrait.mp4 \
  --width 1080 --lead-in 8 --tail 8
```

The default is a centered 1080×1920, 30 fps H.264/AAC clip with key lock, four
beats before the transition and eight beats after it, subject to source/loop
bounds. The optional tone roll or mixer and waveforms reflect the private real
playback engine. See the “Portrait transition video” section of
[ARCHITECTURE.md](ARCHITECTURE.md) for current implementation contracts.

Export does not upload anything. It must not edit transition recipes, grids,
permanent cues, loops, or source audio; validation failures should be reported
rather than repaired implicitly. Existing MP4 destinations are not overwritten.

## Publication handoff

Publishing is a separate, explicitly requested workflow. The preferred caption
is `Song A to Song B #DJ #DJTransition #Gravitino`. Verify the intended account,
video, and current permission before using Buffer's direct publishing flow.

Maintain a permanent cross-batch posting register in the user's private
Gravitino publishing directory as well as `publishing-ledger.json` in each
batch's output directory. The personal skill documents the register path and
local synchronization/check helper. Track transition UUID/source hash, media
hash, caption, status, and verified TikTok URL; retain uncertain submissions so
an interrupted run cannot blindly repost. Keep the private register out of Git.

Maintain `publishing-ledger.json` in each batch's output directory, recording
source/video/caption/status and verified TikTok URLs. Inspect that receipt and
Buffer Sent/Queue before posting to avoid duplicates. Save `submitting` before
the final publish click, click once, and inspect the result before any retry.
A draft, queued post, notification handoff, or processing item is not a verified
public post. Stop on quota, authentication, CAPTCHA, or publication failure;
never bypass limits or pay for upgrades without a separate request.

The ledger and outputs let a future agent resume without the original chat.
Keep credentials and login/session data out of all workflow files. This document
is a procedure, not continuing authorization to publish or repost.

# Not finished, not in the released DLL

For people who build and test themselves. **Copy your saves first.**

## Collecting an autosave's actors on several threads (`SaveGatherParallel`, `src/save_gather.cpp`)

The largest part of an autosave's frame is collecting: the game turns every actor near you into bytes, one after the other, on the game thread. This experiment does that part on helper threads once the actors' own events have run.
In the test copy it took the frame of a town save from 50 to 41 ms, with about 173,000 objects done both ways and no difference.

**State: do not use it with saves you care about.** It has a known flaw: its table of classes is keyed by a class's address, the game unloads classes while you travel, and another class at the same address inherits the old verdict.
A released `version.dll` cannot switch it on. Only the test rig can (`tests/rig`, built with `-DLPF_RIG`), with this in the ini:

    [Experimental]
    ; 0 off, 1 on, 2 everything both ways and compared, nothing moved, 3 also classes whose Serialize was not read (tests only)
    SaveGatherParallel=2

Still to do: fix the class table, read the four `Serialize` functions it relies on and list them in `kReviewed`, then measure again and compare every save in full (`VerifySaves=2`).
[What was measured and why it stopped](../docs/findings.md#not-in-the-release-collecting-on-several-threads-save_gathercpp).

## Gone: `save-in-background.patch`

Until 2.1 this folder held a half-finished patch that wrote an autosave's records after its frame. It was dropped for `SaveReuse` (in the DLL since 2.2), which gets its gain without anything running after the frame.
The patch no longer applies to the source; it is still in the repository's history at tag `v2.1.0`.

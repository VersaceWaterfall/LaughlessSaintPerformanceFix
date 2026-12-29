# Not finished, not in the released DLL

One piece of work that was stopped half way, for people who build and test themselves. **Copy your saves first.**
(`SpreadNPCs` was here until 2.0 and is part of the DLL since 2.1.)

## `save-in-background.patch`: write an autosave's records after its frame (`SaveInBackground`)

The game already writes the *file* of an autosave on a background thread, but makes its *bytes* on the game thread before. With the patch the frame of the save only collects the actors and writes what comes before and after the records.
The records follow right after it on a few threads, and the game's file writer waits for them. Everything that could change a record first waits until they are written. Saves for a level change and by hand are still made inside the frame.

**State: do not use it with saves you care about.** An earlier build ran once: three autosaves, all three compared in full and identical. The version here was changed after that; it compiles, but it has not run in the game, its gain was not measured, and nobody has reviewed it.

**To try it:** `git apply experiments/save-in-background.patch`, set `VerifySaves=2`, and look for `DIFFERS` in the log.

Still to do: an A-B-B-A measurement, quick saves right after each other, quitting and going to the menu while records are being written, loading a save made this way.

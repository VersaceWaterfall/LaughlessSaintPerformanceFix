# Not finished, not in the released DLL

Nothing at the moment.

The experiment that was here until 2.2, collecting an autosave's objects on several threads, is `SaveGatherParallel` in 2.3:
[what it does and how it was checked](../docs/findings.md#11-collecting-on-several-threads-save_gathercpp-since-23).

For people who build the test rig (`tests/rig`, built with `-DLPF_RIG`; never put it into a game you play): two switches exist only there, in the ini:

    [Experimental]
    SaveGatherParallel=2
    SaveKeepBuffers=0

`SaveGatherParallel=2` makes every save do every object both ways and compare, without moving any; with `VerifySaves=2` each save is compared as a whole as well. `SaveKeepBuffers=0` switches the kept buffers of
`SaveReserve` off, to measure them.

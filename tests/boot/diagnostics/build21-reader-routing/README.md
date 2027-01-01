# Build 21: where does a live reader request stop?

This is a **review-only follow-on to the live overlay in #724**, not a workflow or a change to Andesite. A process list and a default sink cannot tell whether the speech client reached a running sink. Nothing here changes a boot-test pass, an image, the installed-system probe, a mixer or a service. It does not test speech intelligibility.

`prepare` only modifies a **disposable checkout** of `45e9b972ffda8c655db21bcb6851741f8530a75e` whose `tests/boot/run` already has #724's original live overlay, SHA-256 `59fbc9ed30948348a31b9dbca9704163decebaa77a38a686131df4c24e955963`. It checks its inputs and resulting bytes. From this reviewer branch:

```sh
python3 tests/boot/diagnostics/build21-reader-routing/test_status.py
python3 tests/boot/diagnostics/build21-reader-routing/prepare /path/to/separate-prepared-live-harness
```

The offline tests need the pinned build commit in the local Git object database. There is no custom runner or dispatch. An owner choosing another diagnostic must review and pin both resulting files and the #724 image identity. The existing workflow pins remain untouched; do not disable or relax them.

## What runs, and what does not

* Only the exact original **live** `no sound after the reader action` failure can reach this probe. No code is added to capture, setup, greeter, installed login or pass paths. QEMU HMP `info capture` must then return exactly empty; an active capture, an unexpected reply, a monitor error or the wrong VM means no additional cue. The original failure is re-raised even if diagnostics fail.
* The current live user's terminal fetches one hash-pinned program from the existing guest-to-loopback test server. It runs without elevation and without recording; its output is fixed tokens and integers. Only the existing live VM's noninteractive serial `tee` uses `doas -n`. No broad session/process logs, command lines, raw graph, key events, private text or sound are returned. No password is entered.
* `manager` and `client` are the **session bus name owners** for labwc's accessibility manager and Orca's keyboard monitor. Neither is proof a key was handled. After the first baseline the host sends `Insert+T`; after a second baseline the helper sends one fixed, nonsensitive sentence directly through `spd-say`/eSpeak NG, bypassing Orca. A busy or unknown baseline makes attribution ambiguous. `request=ok` is the client's exit status, **not** proof of speech.
* Bounded snapshots count output streams with `media.role=Accessibility`, direct links to audio sinks, direct active links to ALSA sinks, and playback subdevices whose kernel state is `RUNNING`. Only aggregate maxima per phase are returned. Missing snapshots are counted as errors; zero snapshots are not evidence of silence. Inactive streams can linger; intermediate filters may not produce a direct link. Kernel PCM state is not specific to the speech client. Even a running sink is not proof of audible PCM.

A direct control with active links but no such evidence in the Orca window points toward the reader/cue path. A present stream without active links distinguishes routing from failure to create a stream. Either outcome guides the next check; neither replaces the original PCM gate.

## Synthetic control evidence

The exact guest helper was run unprivileged in two fresh diskless, NIC-less QEMU 10.0.13 VMs. Neither VM had a sound card or recorder. Both used a synthetic null sink, no Orca, and Debian builds of PipeWire 1.6.12, Speech Dispatcher 0.12.1 and eSpeak NG 1.52.0. All four sampling windows produced 20 valid snapshots and zero errors. Both had quiet baselines and no source in the idle cue window. With no routing policy the direct request created one Accessibility source, no running source and no links; its client remained pending. With WirePlumber 0.5.21 the direct request produced one running source and two active sink links, and the client completed. Both correctly reported zero active ALSA links and zero kernel PCM devices. The empty-capture sentinel was also checked on stopped, device-free QEMU; the pinned QEMU 8.2.2 implementation prints one entry per open capture and nothing for an empty list.

These controls validate the observer, not the Andesite ISO, its HDA device or the cause of #21. No ISO was transferred or dispatched for this work.

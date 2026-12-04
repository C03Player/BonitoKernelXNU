# Speaker support for the hosted iOS

Status 2026-12-04: **sound made by iOS reaches the phone's speakers' driver** on temporary test boots (RAM copy of iOS only, nothing
saved). Two ringtone previews in Settings and a sound at startup arrived on Linux (3 to 4.5 s each, 16-bit peaks 3635 to 11878) and were
handed to `aplay`, also with Apple's `VirtualAudio` unmodified. The user heard it from the speakers. Not installed in the saved iOS or in slot B.

Path: iOS app -> mediaserverd -> VirtualAudio -> our `SweetAudio.driver` (`bonito/userland/sweetaudio`, built by CI) -> TCP
192.168.77.1:6501 -> `host/audio/audiobridge.c` on Linux -> `aplay`. `host/audio/va-in.sh` (XNU_PRESTART) moves `VirtualAudio.plugin`
back from `HAL.disabled` and installs our driver; it no longer crashes mediaserverd.

What VirtualAudio needs from the driver:
- a device with UID `Speaker` (becomes port `pspk`);
- an input device with UID `Hawking` (port `phki`), silence will do: the speaker route asks for a second, mandatory device (`vhaw`) and
  without it every route falls back to `Null_Device` and ringtone previews fail with `Route change failed: nort`.

Headphone jack: iOS knows nothing of it. The receiver reads the sound card's jack switch and sends the same stream to the headphone codec
(MultiMedia1 -> LPI_MI2S_RX_0, RX1/RX2 -> HPHL/HPHR, -30 dB) instead of the speakers; test beeps were heard in the earphones (user, 2026-12-04).

Open: volume (Linux holds the amplifiers at -30 dB, and iOS's volume buttons are not connected to it); microphones, calls; whether long playback stays free of dropouts; making it permanent (saved iOS, boot image).

Needed on Linux (`host/audio/try.sh`, then `host/audio/beep.sh` with a WAV in /tmp/beep.wav): qrtr, qrtr-smd and qcom_sysmon before the
audio processor starts, q6afe-clocks, and `Global_cal.acdb`. Route: "SEC_TDM_RX_0 Audio Mixer MultiMedia1", both amplifiers' "AMP Enable
Switch", volume turned down from the full-scale default, hw:0,0. Do not stop the audio processor through remoteproc: it hung, and the
phone could then only be restarted with the buttons.

1. Linux: the mainline device tree has the card (`qcom,sdm660-sndcard`, driver `snd-soc-sm8250`), two CS35L36
   speaker amplifiers on SECONDARY_TDM_RX_0, and the audio processor (ADSP) whose firmware is `/firmware/adsp.mbn` in the vendor image
   (`bonito/tools/ext4.py --base $((4492*4096))`). `host/audio/bundle.sh` packs drivers, ALSA tools and firmware; `host/audio/try.sh` loads
   them on a maintenance boot.
   Care: nothing here protects the speakers (no calibration or thermal model in the mainline driver). Keep the volume low.
2. iOS: audio drivers are AudioServerPlugIn bundles in `/System/Library/Audio/Plug-Ins/HAL` (factory in Info.plist: CFPlugInFactories,
   type 443ABAB8-E7B3-491A-B985-BEB9187030DB).

## Finding out why VirtualAudio refuses something

Its routing explains itself only in debug log lines, which iOS does not keep. `host/audio/vadebug.py` rewrites a copy of its program so
they are logged at the normal level (for the RAM copy only; `va-in.sh` installs `/tmp/VirtualAudio` if present). Removing its verbosity
tests everywhere broke its start-up, so only RoutingManager's are removed.

Reading iOS logs from Linux: `modprobe nls_utf8 hfsplus`, a read-only dm linear device over `/dev/mapper/iosroot` of exactly the HFS+
volume's size (volume header at byte 1024), mount, then `host/tracev3.py`.

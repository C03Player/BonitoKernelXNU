# Speaker support for the hosted iOS

Status 2026-12-03: research and packaging only. Nothing has been played yet, on Linux or iOS.

1. Linux (next, needs the phone): the mainline device tree has the card (`qcom,sdm660-sndcard`, driver `snd-soc-sm8250`), two CS35L36
   speaker amplifiers on SECONDARY_TDM_RX_0, and the audio processor (ADSP) whose firmware is `/firmware/adsp.mbn` in the vendor image
   (`bonito/tools/ext4.py --base $((4492*4096))`). `host/audio/bundle.sh` packs drivers, ALSA tools and firmware; `host/audio/try.sh` loads
   them on a maintenance boot. Mixer settings are not known yet.
   Care: nothing here protects the speakers (no calibration or thermal model in the mainline driver). Keep the volume low.
2. iOS (open): audio drivers are plug-ins in `/System/Library/Audio/Plug-Ins/HAL` (BTAudioHALPlugin, AppleUSBAudio, ...). Intended: our own
   such plug-in as a speaker that sends samples to Linux, like the Bluetooth bridge. Unknown: whether mediaserverd loads it, and whether
   iOS's routing will choose it.

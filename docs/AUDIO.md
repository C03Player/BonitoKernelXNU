# Speaker support for the hosted iOS

Status 2026-12-03: on the phone's Linux the sound card appears ("Google Pixel 3a") and quiet test beeps through `aplay` were heard (user,
2026-12-04). Nothing on the iOS side.

Needed on Linux (`host/audio/try.sh`, then `host/audio/beep.sh` with a WAV in /tmp/beep.wav): qrtr, qrtr-smd and qcom_sysmon before the
audio processor starts, q6afe-clocks, and `Global_cal.acdb`. Route: "SEC_TDM_RX_0 Audio Mixer MultiMedia1", both amplifiers' "AMP Enable
Switch", volume turned down from the full-scale default, hw:0,0. Do not stop the audio processor through remoteproc: it hung, and the
phone could then only be restarted with the buttons.

1. Linux: the mainline device tree has the card (`qcom,sdm660-sndcard`, driver `snd-soc-sm8250`), two CS35L36
   speaker amplifiers on SECONDARY_TDM_RX_0, and the audio processor (ADSP) whose firmware is `/firmware/adsp.mbn` in the vendor image
   (`bonito/tools/ext4.py --base $((4492*4096))`). `host/audio/bundle.sh` packs drivers, ALSA tools and firmware; `host/audio/try.sh` loads
   them on a maintenance boot.
   Care: nothing here protects the speakers (no calibration or thermal model in the mainline driver). Keep the volume low.
2. iOS (open): audio drivers are plug-ins in `/System/Library/Audio/Plug-Ins/HAL` (BTAudioHALPlugin, AppleUSBAudio, ...). Intended: our own
   such plug-in as a speaker that sends samples to Linux, like the Bluetooth bridge. They are standard AudioServerPlugIn bundles (factory in Info.plist: CFPlugInFactories, type
   443ABAB8-E7B3-491A-B985-BEB9187030DB). Unknown: whether mediaserverd loads one of ours, and whether
   iOS's routing will choose it.

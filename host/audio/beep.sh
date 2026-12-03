#!/bin/sh
# beep.sh (on the phone's Linux, after try.sh): quiet beeps from both speakers. The amplifiers start at full volume: it is turned down first,
# because nothing here protects the speakers. Boost stays off.
set -e
for s in Top Bottom; do
	amixer -q -c 0 cset name="$s Digital PCM Volume" 576	# of 816, 0.125 dB a step: -30 dB
	amixer -q -c 0 cset name="$s Analog PCM Volume" 10	# of 19
done
amixer -q -c 0 cset name='SEC_TDM_RX_0 Audio Mixer MultiMedia1' on
for s in Top Bottom; do amixer -q -c 0 cset name="$s AMP Enable Switch" on; done
aplay -q -D hw:0,0 /tmp/beep.wav; echo "aplay: $?"
for s in Top Bottom; do amixer -q -c 0 cset name="$s AMP Enable Switch" off; done

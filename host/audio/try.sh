#!/bin/sh
# try.sh (on the phone's Linux, with audio.tgz in /tmp): load the sound drivers and the audio processor, show the card. Plays nothing.
tar xzf ${1:-/tmp/audio.tgz} -C / || exit 1
for m in qrtr qrtr-smd qcom_sysmon qcom_pd_mapper snd-soc-msm8916-digital snd-soc-msm8916-analog snd-soc-rt5514 snd-soc-cs35l36 q6afe-clocks q6asm-dai q6routing q6afe-dai q6voice-dai snd-soc-sm8250; do
	modprobe "$m" || echo "no module $m"
done
for r in /sys/class/remoteproc/*; do
	case $(cat "$r/name" "$r/firmware" 2>/dev/null) in *adsp*) [ "$(cat "$r/state")" = running ] || echo start > "$r/state"; echo "adsp: $(cat "$r/state")";; esac
done
sleep 8
cat /proc/asound/cards
cat /sys/kernel/debug/devices_deferred 2>/dev/null | grep -iE 'sound|codec|lpass|q6' | head
dmesg | grep -iE 'cs35l36|q6|asoc|snd|adsp' | tail -15

#!/usr/bin/env python3
"""Where the hosted system spends its time: host/profile.py [SECONDS] (phone booted, `usbbridge.py serve 2323:23` running).

Reads only counters, apart from xnu.ko's `perf` switch, which it turns on and back off. Reports, over the interval:
  - each Linux thread's CPU time (XNU's CPUs are the threads of insmod; the rest is the host's own work)
  - xnu.ko's host calls: share of one CPU and count per kind; iOS's user-space exceptions (system calls, page faults)
  - CPU and GPU clock speeds, memory, disk traffic
  - each iOS process's CPU time (a kernel with linux64_dump_times: xnu.ko's dump_threads=2). Threads that exit in between are not seen
Time is not split further: not by iOS thread or function.
"""
import os, re, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
CALLS = {810: 'idle (XNU waiting, not load)', 811: 'host interrupt', 812: 'wall clock', 816: 'net send', 817: 'net receive',
         818: 'input', 819: 'keystore', 820: 'disk', 821: 'disk size', 822: 'random', 823: 'service send', 824: 'service receive',
         825: 'host state', 826: 'camera', 830: 'host service (GPU and others)', 840: 'CPU start', 841: 'send IPI',
         996: 'console write', 998: 'kernel log'}

SNAP = r'''
echo @T; cat /proc/uptime
for t in /proc/[0-9]*/task/[0-9]*; do read -r l < $t/stat 2>/dev/null && echo "$l"; done
echo @F
for p in /sys/devices/system/cpu/cpufreq/policy*; do echo "${p##*/} $(cat $p/related_cpus | tr ' ' ,) $(cat $p/cpuinfo_max_freq)"; cat $p/stats/time_in_state 2>/dev/null; done
echo @G
for d in /sys/class/devfreq/*; do echo "${d##*/} $(cat $d/cur_freq) $(cat $d/max_freq)"; cat $d/trans_stat 2>/dev/null; done
echo @M; grep -E 'MemTotal|MemAvailable|CmaTotal|CmaFree' /proc/meminfo
echo @D; cat /proc/diskstats | grep -E 'mmcblk0 '
'''


def sh(cmd, timeout=60):
    env = dict(os.environ, PSH_TIMEOUT=str(timeout))
    return subprocess.run([sys.executable, '-I', os.path.join(HERE, 'psh.py'), cmd], env=env, capture_output=True,
                          timeout=timeout + 15).stdout.decode(errors='replace')


def snap():
    out, part = {}, None
    for line in sh(SNAP).splitlines():
        line = re.sub(r'^(~ # )+', '', line)  # the shell's prompts in front of the first lines
        if line.startswith('@'):
            part = line[1:]
            out[part] = []
        elif part:
            out[part].append(line)
    return out


def ios_times():
    """{pid: (name, CPU nanoseconds)} from XNU, or {} when the kernel does not answer"""
    log = sh('dmesg -c > /dev/null; echo 2 > /sys/module/xnu/parameters/dump_threads; for i in 1 2 3 4 5 6 7 8; do sleep 1; '
             'dmesg | grep -q "linux64 cputime end" && break; done; dmesg | grep "linux64 cputime"')
    return {int(m[1]): (m[3].strip(), int(m[2])) for m in re.finditer(r'linux64 cputime (\d+) (\d+) ([^\n]*)', log)}


LAT = ('thread waits for an idle CPU', 'thread waits for a busy CPU', 'IPI sent until taken')
LAT_EDGES = ('<10us', '<30us', '<100us', '<300us', '<1ms', '<3ms', '<10ms', 'longer')


def latencies():
    """{kind: (bucket counts..., sum in us)} since boot, or {} for a kernel without them (printed with the CPU times)"""
    log = sh('dmesg | grep "linux64 latency"')
    return {int(m[1]): [int(x) for x in (m[2] + ' ' + m[3]).split()]
            for m in re.finditer(r'linux64 latency (\d) ((?:\d+ ){8})sum_us (\d+)', log)}


def threads(lines):
    r = {}
    for l in lines[1:]:
        m = re.match(r'(\d+) \((.*)\) (.*)', l)
        if m:
            f = m.group(3).split()
            r[int(m.group(1))] = (m.group(2), int(f[11]) + int(f[12]), int(f[36]))
    return r


def freq(lines):
    r, cur = {}, None
    for l in lines:
        f = l.split()
        if f and f[0].startswith('policy'):
            cur = f[0]
            r[cur] = (f[1], int(f[2]), {})
        elif cur and len(f) == 2:
            r[cur][2][int(f[0])] = int(f[1])
    return r


def main():
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 30
    sh('echo 1 > /sys/module/xnu/parameters/perf; dmesg -c > /dev/null 2>&1; true')
    ia, ta0 = ios_times(), time.time()
    la = latencies()
    sh('dmesg -c > /dev/null; true')
    a = snap()
    time.sleep(secs)
    b = snap()
    log = sh('dmesg | grep -E "xnu: perf|SWEET LIVELOCK"; echo 0 > /sys/module/xnu/parameters/perf')
    ib, tb0 = ios_times(), time.time()
    lb = latencies()
    dt = float(b['T'][0].split()[0]) - float(a['T'][0].split()[0])

    print(f'== Linux threads, share of one CPU over {dt:.1f} s')
    ta, tb = threads(a['T']), threads(b['T'])
    hz = os.sysconf('SC_CLK_TCK')
    used = sorted(((v[1] - ta.get(k, (0, 0, 0))[1]) / hz / dt * 100, k, v[0], v[2]) for k, v in tb.items())
    for pct, tid, name, cpu in used[::-1][:20]:
        if pct >= 0.5:
            print(f'{pct:6.1f}%  {name} (tid {tid}, last on cpu {cpu})')
    print(f'{sum(u[0] for u in used):6.1f}%  all threads (800% = 8 CPUs)')

    print('== xnu.ko host calls (share of one CPU, calls per second)')
    ticks, calls, el0, span = {}, {}, {}, 0
    # the first report after switching on may cover everything since boot: leave it out
    for line in [l for l in log.splitlines() if 'xnu: perf' in l][1:]:
        m = re.search(r'xnu: perf ms=(\d+)(.*)', line)
        if not m:
            continue
        ms = int(m.group(1))
        span += ms
        for k, pm, n in re.findall(r' (c\d+|other)=(\d+)%o/(\d+)', m.group(2)):
            ticks[k] = ticks.get(k, 0) + int(pm) * ms
            calls[k] = calls.get(k, 0) + int(n)
        for k, n, pm in re.findall(r' (svc|dabt|iabt|irq|other)=(\d+)/(\d+)%o', m.group(2)):
            c = el0.setdefault(k, [0, 0])
            c[0] += int(n)
            c[1] += int(pm) * ms
    if not span:
        print('no "xnu: perf" lines (the monitor reports every 20 s after 3 minutes: use at least 45 s)')
    else:
        for k in sorted(ticks, key=ticks.get, reverse=True):
            name = CALLS.get(int(k[1:]), k) if k != 'other' else 'other'
            print(f'{ticks[k] / span / 10:6.1f}%  {calls[k] * 1000 / span:9.0f}/s  {name}')
        print('== iOS user-space exceptions (share of one CPU until back in user space, includes waiting)')
        for k, (n, t) in sorted(el0.items(), key=lambda x: -x[1][1]):
            print(f'{t / span / 10:6.1f}%  {n * 1000 / span:9.0f}/s  {k}')
    print(f'page fault livelock messages: {log.count("SWEET LIVELOCK")}')

    if ia and ib:
        wall = tb0 - ta0
        used = sorted(((v[1] - ia.get(k, (0, 0))[1]) / 1e9 / wall * 100, k, v[0]) for k, v in ib.items())[::-1]
        print(f'== iOS processes, share of one CPU over about {wall:.0f} s')
        for pct, pid, name in used[:15]:
            if pct >= 0.5:
                print(f'{pct:6.1f}%  {name} (pid {pid})')
        print(f'{sum(u[0] for u in used if u[0] > 0):6.1f}%  all processes')
    else:
        print('== iOS processes: this kernel does not report them')
    if la and lb:
        print('== waits in iOS over the interval')
        for k, v in sorted(lb.items()):
            d = [x - y for x, y in zip(v, la.get(k, [0] * 9))]
            n = sum(d[:8]) or 1
            print(f'{LAT[k]}: {n} times, mean {d[8] / n:.0f} us, together {d[8] / 1e6:.1f} s;  ' +
                  ', '.join(f'{e} {c * 100 // n}%' for e, c in zip(LAT_EDGES, d[:8]) if c * 100 // n))
    print('== CPU clocks (share of the interval at each speed)')
    fa, fb = freq(a['F']), freq(b['F'])
    for p, (cpus, top, st) in fb.items():
        d = {f: v - fa[p][2].get(f, 0) for f, v in st.items()}
        total = sum(d.values()) or 1
        avg = sum(f * v for f, v in d.items()) / total
        parts = ', '.join(f'{f // 1000} MHz {v * 100 // total}%' for f, v in sorted(d.items(), key=lambda x: -x[1])[:4] if v)
        print(f'cpus {cpus}: average {avg / 1000:.0f} of {top // 1000} MHz ({parts})')
    print('== GPU and bus clocks')
    print('\n'.join(l for l in b['G'] if l))
    print('== memory (end of interval)')
    print('\n'.join(b['M']))
    if a.get('D') and b.get('D'):
        x, y = a['D'][0].split(), b['D'][0].split()
        print(f'== storage: read {(int(y[5]) - int(x[5])) // 2} KB, written {(int(y[9]) - int(x[9])) // 2} KB')


main()

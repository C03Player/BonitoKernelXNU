# bonito performance findings (2026-11-18/19)

Measured with the unattended loop (logs/bench1.txt, deny1.txt, gpusvc2.txt):

- **CPU clocks are fine.** `SWEET CPUFREQ` (patch 0130) puts the 6 silver cores at 1708 MHz and the 2 gold cores at 1996 MHz;
  `sweetcpubench=1` (patch 0151) measures 1995 M dependent adds/s on a gold core (1 per cycle) and 853 M/s on a silver core
  (the loop runs at 2 cycles per iteration there): nothing to gain.
- **Memory is fine.** 16 MiB buffers, single thread: memcpy 2.0 GB/s, memset 6.8 GB/s, read 2.3 GB/s (normal for this SoC).
- **Storage is the bottleneck.** The eMMC driver (patch 0126 plus later ones in bsd/dev/sweet_ufs.c) runs high-speed 8-bit at 50 MHz,
  polled, one request at a time under one mutex with a bounce buffer. `SWEET EMMC stats` (patch 0153, every 5 s): during the iOS boot
  about 115-126 MB are read per 5 s (about 24 MB/s average, 40-130 KiB per request, 20-30 requests queued behind the lock) for about
  50 s, about 1.5 GB in total. The silent stretches in the boot log (launchd's `xpcroleaccountd` boot task takes 36-100 s) are this.
- **Crash loops without a GPU** (touch5.txt): AegirPoster 34 per boot, the speech synthesizers (SiriTTSSynthesizerAU, MacinTalkAUSP,
  KonaSynthesizer) 12 each. `sweetdeny` (bonito/tools/mkios.sh) cuts them to 2 and 1 (deny1.txt).

Plan: eMMC HS200 (200 MHz, 8-bit SDR, about 4-6x the throughput). The controller is "qcom,sdhci-msm-v5" at 0x7c4000 with HS400, HS200
and DDR listed in the DT. Qualcomm's own tuning is in sdhci-msm.c (work/ref/sdhci-msm.c from the LineageOS msm-4.9 tree): vendor
registers at the hc base (SDCC v5 offsets): CORE_DLL_CONFIG 0x200, CORE_DLL_STATUS 0x208, CORE_VENDOR_SPEC 0x20c, CORE_DLL_CONFIG_2
0x254, CORE_DDR_CONFIG 0x258, CORE_DLL_USR_CTL 0x388; DLL init (reset, power down, freq select by clock, release, enable, wait for
lock), then for each of 16 grey-coded phases send CMD21 (128-byte block for an 8-bit bus) and compare with the JEDEC pattern, pick the
middle of the longest run of good phases. Safety plan: read a 16 MiB region at 50 MHz first, hash it, switch to HS200, tune, read it again and
compare several times; on any mismatch redo the whole controller init without HS200. Writes only ever go to the partition, and the first
HS200 session verifies a scratch write/read in the unused part of userdata.


## eMMC HS200 (patch 0154, boot-arg `sweeths200=6`, default off)

Verified on the phone (2026-11-19): SDCC version 0x1000006c (major 1, minor 0x6c = low byte, so the updated DLL reset is used),
DLL locks at 200 MHz, CMD21 tuning finds good phases 0xdfff / 0xffff and picks phase 8, 16 MiB at LBA 0x400000 reads back identical
three times. Reads reach 35-41 MB/s while busy (50 MHz high speed: ~22 MB/s). launchd boot tasks that took 20-50 s now take ~3 s
and SpringBoard starts about 45 s after the kernel (it used to be 100+ s), when the boot does not hit the process stall below.

How it was found (all in the patch): `sweeths200=N` runs only the first N steps (1 baseline read, 2 CMD6, 3 clock, 4 DLL, 5 tuning,
6 everything); 41-45 stop inside the DLL sequence; 8 and 9 are probes of the failure path. The stages restore 50 MHz in place and
succeed, because the failure path itself is broken: starting over with a full `ufs_take_over_host()` after a failed HS200 attempt
hangs the phone (probe 8; only the watchdog gets it back; cause not found). A data command that fails while HS200 runs now falls back to
50 MHz high speed in place (`emmc_hs200_recover`) and retries once.

Lessons: the SDCC minor version is `MCI_VERSION & 0xff`; a hang before the log thread starts leaves no log at all (the recovery then
shows the previous boot's ring: compare with `cmp` against an older log); the ring log mixes boots (find the last `SWEET EMMC: CID`).

## Process stall (not storage)

Independent of HS200 a boot sometimes stops for 15-175 s at one launchd boot task with the eMMC idle (`dirs_cleaner`,
`FinishRestoreFromBackup`, `usermanagerd` seen). `sweetsample=*` (patch 0152) shows the stalled process has ONE thread, always at
the same user pc 0x1e4ff7e0c (a syscall stub) with the same caller: it is blocked before main(). Patch 0155 adds the syscall number
and kernel wait state to the sample to find what it waits for.

### The stall is a kernel CPU spin (2026-11-19, patch 0155 sample)

`mount_hfs` (a child of launchd's mount-phase-1 task) at the 40 s sample: kernel state TH_RUN, no wait event, on CPU 0, CPU time user 3.8 s /
**sys 34.5 s**; at the next sample 120 s later user 15.7 s / sys 142.6 s, same user pc and sp both times. So the stalled process is not
waiting for anything: it burns CPU almost entirely in the kernel while its saved user state does not change. A livelock such as a
page fault (or syscall restart) that repeats without making progress fits, and a random duration (15-175 s) fits something that
eventually resolves (a lock, a page state, memory pressure). Patch 0155 now also prints the kernel call chain (cross call to the CPU,
frame pointer walk, unslid addresses; look them up with `nm` on the kernel from the CI artifact).

### The stall is a user page fault that repeats (kernel call chain, 2026-11-19)

Two samples of the spinning thread (`launchd_cache_loader`, 95 s and 215 s) with the unslid kernel addresses looked up in the CI kernel
(`llvm-nm -n --defined-only kernel.development.sweet`): the interrupted code is inside
`fleh_synchronous -> sleh_synchronous -> handle_user_abort -> vm_fault -> vm_fault_internal -> vm_fault_enter ->
vm_fault_pmap_enter_with_object_lock -> vm_fault_attempt_pmap_enter -> pmap_enter_options(_internal)`. So a user page fault is handled, the kernel
maps the page, the process faults again at the same instruction, and that repeats (99 % of its time is kernel time) until something changes after
15-175 s. Next: print far/esr of the last exception (patch 0155) to see the address and the fault kind (translation, access flag, permission,
instruction or data), then compare with how this port's pmap sets up PTEs (16K pages, execute permission, AF, shareability).

### What the repeated fault is (far/esr, TLB experiment)

`esr 0x92000047` = EC 0x24 (data abort from EL0), WnR=1 (a write), DFSC 0x07 (translation fault, level 3), at an address in the process's own
`__DATA` (e.g. far 0x104c38008), always at the same pc (a libsystem/dyld store). The pmap HAS a mapping for the address (`pmap_find_phys` returned a
valid page, e.g. pa 0x10cb9c000) but the hardware keeps reporting "no valid descriptor". `tlbi vmalle1is` on all CPUs does NOT help (system time
+0.90 s per second afterwards, same far and pc), so it is not a stale TLB entry. Remaining suspects: the table walker not seeing the PTE the kernel
wrote (non-coherent walk: the line sits dirty in a cache until it is evicted, which would explain the random 15-175 s), or a PTE the pmap writes in a
form the hardware treats as invalid (16K granule/level 3 handling). Experiment `sweetsampletlbi=2`: clean the data caches of every CPU
(CleanPoC_Dcache) and see whether the stuck thread moves on.

### The page tables are right and the hardware still faults (2026-11-19)

Hand walk of the stuck address (patch 0155, 16K granule, T0SZ 17, TTBR0 == pmap root and same ASID, TCR IPS 2 = 40 bit PA):
`L1[0]=0x10a298003 L2[129]=0x10a700003 L3[1064]=0x6000010a6fce43`: a valid page descriptor (type 3, AF 1, AP 1 = EL0 read/write, SH 2 = outer
shareable as XNU sets it, AttrIdx 0, PXN/UXN 1/1, nG 1, OA 0x10a6fc000). The CPU reports a level 3 translation fault for a store to it, repeatedly, for
15-175 s. Neither `tlbi vmalle1is` nor a clean of every CPU's data caches (set/way) helped. In all samples the root table, L3 table and the page are
above 4 GiB (0x1_0000_0000+): the stalls could be tied to pages from the upper half of DRAM (not proven: no sample of a healthy fault to compare).
Experiments `sweetsampletlbi=3` (dc civac of the descriptor's line) and `=4` (break-before-make rewrite) test whether the walker just needs the
entry rewritten.

Result of experiments 3 and 4 (2026-11-19): `dc civac` of the descriptor's line and a break-before-make rewrite, both executed from the SAMPLER's CPU, do not free
the thread (system time +0.90 s per second, same far/pc). They ran on the wrong CPU, and the earlier whole-cache clean (set/way) only writes back,
it does not invalidate. If the stuck CPU holds a stale cached copy of the L3 table line (the descriptor was written by another CPU and the line is not
snooped: every XNU PTE here is Outer Shareable, SH=2, and the SoC may only keep Inner Shareable coherent), only an invalidate executed on THAT CPU
helps, and the entry becomes visible when the stale line is evicted at some random later time. Experiments `sweetsampletlbi=5` (flush every CPU's data
cache with an xcall) and `=6` (`dc civac` of the descriptor on the stuck CPU) test exactly that. If it holds, the fix is inner shareable PTEs
(and TCR_EL1.SH0/SH1) in the arm64 pmap.

## HS200 is not stable over time (first hands-on boot, 2026-11-19 16:00)

A hands-on boot with `sweeths200=6` and no auto restart ran 14 minutes (78 s to 936 s), then the eMMC started failing every command with error -1
(the error interrupt 0x8000 is cleared before the message reads it, hence `int 0x0`): first a write of 8 blocks at 0x1f90168 (925.5 s), then everything.
Processes could not page in code, got SIGBUS ("Too many corpses being created"), launchd died with SIGBUS and the kernel panicked
(`initproc exited -- exit reason namespace 2 subcode 0xa`). 50 MHz high speed never did this in earlier long runs, so the single tuning at boot is not
enough once the card warms up (the sampling phase drifts), and the in-place fallback in `emmc_data_cmd` did NOT trigger: no "HS200 error: falling back"
line anywhere in the log although the kernel contains the string and `HS200 active` was printed at 77 s. Next: print `hs200_active` in the failure path,
and add a retune (re-run the 16-phase tuning) before falling back. HS200 stays off by default (`sweeths200=0`), the hands-on image is
`bonito/tools/boot-manual.sh RUN_ID sweeths200=0`.

### The stall needs more than one CPU (2026-11-19 19:00)

Same kernel, same root, boot-arg `cpus=1`: no stall at all. launchd boot tasks 125.7 -> 131.9 s (SpringBoard exec 6 s after launchd, backboardd 141 s); the same image
with `cpus=8` sat 134 s and 150 s in two stalls. So the page fault livelock (valid PTE, hardware keeps reporting a level 3 translation fault, TLB flushes and
cache flushes on the stuck CPU do nothing) only happens with several cores. Candidate: every PTE and the TCR walk attributes are Outer Shareable (SH=2) as XNU sets
them for Apple's fabric; on the Kryo 360 (A55/A75, DynamIQ) only Inner Shareable memory is kept coherent between cores, so one core's PTE write stays in its cache while
another core's table walker reads stale memory until the line is evicted (random delay). Patch 0158 makes SH_OUTER_MEMORY = 3 and TCR SH0/SH1 inner (what Linux uses).
`CPUS=N` in mkios.sh selects the core count.

### The stall depends on the number of CPUs (2026-11-20, 18 boots, kernel run 44665296319, logs/sw*.txt)

Time from the kernel's first line ("Serial requested") to `exec SpringBoard`, sweetgpu=6 sweetmtl=2, same image each time (the CPUs are numbered
silver first: 0-5 Kryo 360 Silver = A55, 6-7 Gold = A75):

| cpus | SpringBoard at | stalls |
|---|---|---|
| 1 | clean (earlier runs; but only 1 core) | 0 |
| 2 | +7, +8, +8 s | 0 of 3 |
| 3 | +25, +23, +23 s | 0 of 3 |
| 4 | +207, +9, +64 s | 2 of 3 |
| 6 (silver only) | +175, +127 s, none within 330 s | 3 of 3 |
| 8 | +8, +351, +8, +263, +11 s | 2 of 5 |

So the stall is a multi-core race, not a Gold-core or cluster-crossing problem (it happens with silver cores only), and its chance grows with the core count.
During a stall the kernel stays alive (timers, GPU idle tests) while one userland thread spins in the kernel on a level 3 translation fault for a page whose
descriptor is valid; TLB maintenance, cache maintenance on the stuck CPU, Inner Shareable page-table walks and the GPU mapping fix change nothing.
Until the race is found `bonito/tools/mkios.sh` defaults to `cpus=3` (set `CPUS=N` to override). Next candidates: a missing barrier or a lock in the
asm-pmap path of patch 0006 (pmap_enter vs the fault retry on another CPU), or an erratum that needs an ACTLR/CPUACTLR workaround on the A55.

### The livelock is per CPU and is cured by moving the thread (patch 0170, 2026-11-20, kernel run 44702526110, logs/lva..lvd.txt)

Patch 0170 counts, per thread, consecutive user translation faults at the same pc and address; at 64 repeats (a real fault needs one retry) it binds the thread to
another running CPU for one reschedule and logs `SWEET LIVELOCK`. Four cpus=8 boots: SpringBoard at +7 s every time (before: stalls of 4-6 minutes in
2 of 5 boots, 3 of 3 with cpus=6), and 78, 82, 84 and 99 livelock events per boot. 75-90 of them were freed by the first move (repeat count stays 64);
a few needed two to four moves. So:

- the livelock is NOT rare: it hits dozens of times per boot, on every CPU (silver and gold), at a handful of stores (pc 0x1f7d3be0c, 0x201bbbcd8: dyld and libsystem
  writing to `__DATA` at page offset +8 right after the page was mapped), in 60+ different threads. Before the mitigation each one lasted until something
  moved the thread: milliseconds on a busy system and minutes on an idle one, which is also the "slow, glitchy" feel of every process start;
- the stuck state is private to the CPU that took the fault (a different CPU sees the same mapping at once), which matches a per-core TLB or walk-cache fault
  that `tlbi` on that core does not clear. The root cause is still open (candidates: an A55/A75 erratum around TLB/walk-cache handling of just-created
  PTEs in a 16K-granule table, or a missing barrier between the PTE store and the fault return); the migration is a workaround, not a fix.
- the default is back to `cpus=8` in bonito/tools/mkios.sh.

Also (same day): `bonito/tools/disable-jobs.py` sets Disabled=true on launchd jobs that cannot run here (bluetoothd, WirelessRadioManager, fairplayd.H2, atc, lskdd,
remotepairingdeviced, useractivityd): a 3 hour hands-on boot logged 8551 xpcproxy launches because launchd kept restarting them (lskdd every 1 s, others every 4-10 s);
after disabling them the steady launch rate fell from 1.4/s to 0.5/s. nanotimekitcompaniond and the Spotlight/Siri speech extensions (crash with
sig 6, 12 times each) are the next respawners.

## Hosted: measurements 2026-11-28

Method: fresh boot in RAM mode, Settings open, 50 swipes at a fixed 1.5 s pace, mean of the display's 5 s swap counts. Swipes sent as
fast as the commands return are not comparable between configurations (they finish twice as fast on a less busy system).

| Configuration | Frames per second |
|---|---|
| as shipped, kernel run 46081853311 | 15.2 |
| as shipped, rebuilt kernel (run 46106759904) | 15.5 |
| `fairplayd`, `lskdd`, `bluetoothd`, `wifip2pd`, `CommCenter` kept from starting (one run, not on a fresh boot) | 12.1 |
| 3 CPUs (`XNU_CPUS=3`), rebuilt kernel, one run | 11.5 |
| 6 CPUs, rebuilt kernel, one run | 14.3 |

Stopping the services that restart in a loop cut program starts (719 to 545 in about 300 s on fresh boots) and the page fault livelock
messages (85 to 25) but did not make scrolling faster, so it is not done.

4 CPUs stay the default. The livelock messages did not stop with 3 CPUs (76 in about 300 s), unlike the direct port's boot stalls.

## Hosted: all the hardware to iOS (2026-11-28, on the user's request)

`xnu-run` now starts XNU on all 8 CPUs with 1856 MB of RAM and a 512 MB GPU pool in a block of its own (`xnu.ko gpu_split=1`), so XNU's RAM
fills the 1920 MB CMA area; smaller setups are tried if the blocks cannot be allocated. Checked: it started on a RAM copy and on the saved
system, home screen drawn, Linux had about 0.8 GB available. Speed was **not measured** (the user stopped the benchmark). Earlier single
runs had 6 CPUs slower than 4 (14.3 against about 15.3 fps), so 4 may still be faster: `XNU_CPUS=4`, or the default in `host/initramfs/xnu-run`.

## Hosted: profiler, two blocks of RAM (2026-11-29)

`host/profile.py [SECONDS]` (phone booted, bridge up): CPU time per Linux thread, xnu.ko's host calls (`perf=1`), iOS's user-space
exception classes, clock speeds, memory, storage. It does not split the time inside XNU by iOS process or function.

**Found and fixed:** the initramfs's status web server ran in a loop on one core (87% of a core) for the whole run: busybox `httpd` lost
its socket as a daemon. `host/initramfs/init` runs it with `-f`.

**Memory under load**, on throwaway copies, 6 programs x 150 MB x 20 rounds of pattern write and check (`persona-stress/memtest.c`), one
run each, DEVELOPMENT kernel:

| iOS RAM (blocks) | GPU pool | All 120 rounds |
|---|---|---|
| 1728 MB (one) | 512 | not finished: 25 rounds in about 12 min, heavy paging from storage |
| 2176 MB (1792 + 384) | 512 | 126 s |
| 2432 MB (1792 + 640) | 256 | 101 s |

No wrong word was read back, no kernel panic. The final `mem-passed` mark never appeared in the two finished runs although every round had
reported: cause unknown. The earlier "stall" with two blocks was memory pressure and a test version in which only one program reported.

**Default now** (a kernel that knows the hole only): `1856:512:1:384:0xe0000000`, 2240 MB for iOS and the 512 MB pool; booted at once,
home screen, Settings and Safari drawn. Option: `XNU_CONFIGS=1856:256:1:640:0xd0000000` (2496 MB, 256 MB pool; booted, apps drawn, the
pool reached 201 MB with a few apps, so it is tight). `...:768:0xc8000000` found no room at boot. Older kernels get the one-block setups.

**RELEASE kernel:** the first build panicked at launchd start. The cause was not code signing (despite the `CS_KILLED` in the message):
exit reason 9/14 is `EXEC_EXIT_REASON_WRONG_PLATFORM`, and only DEVELOPMENT/DEBUG builds let iOS binaries spawn on this machine config.
Fixed (kern_exec.c). Then it ran the memory test in 119 s against 118-129 s for DEVELOPMENT builds, and reached the same boot steps at
about the same times: no gain seen, so DEVELOPMENT stays (CI keeps the unstripped RELEASE file, xnu.ko needs the symbols).

**CPU governor:** memory test 122 s with `schedutil`, 117 s with `performance` (one run each, within the spread of other runs); the
hottest CPU sensor read 35.5 against 43.2 degrees. Not changed. With `schedutil` the two fast cores averaged about 1000 of 1996 MHz.

**GPU clock:** at most 430 MHz. The mainline driver took the chip's speed bin without a warning, and the stock device tree gives bins
0 and 90 the same 430 MHz limit: nothing to gain there. **Do not read the fuses on the test boot** to check: a raw read of qfprom raised
a synchronous external abort and the next read hung a CPU, with no reboot.

**The hosted "page fault livelock" messages were false positives.** Traced (the faulting CPU's tables, `AT S1E0R`, then every write to
the entry): the faulting address was simply not mapped, `vm_fault` mapped it each time, and the same thread's `mach_vm_deallocate`
removed it before its next fault: a program's allocate-touch-free loop at one address (a 16-byte load, `ldur q0, [x0, #0x58]`). The
detector (patch 0170) counted faults by thread, pc and address only. It now counts only faults on addresses that are mapped; the next
run, 20 minutes with the memory test, logged none (5 to some hundred before). This says nothing about the direct port's boot stalls.

**iOS processes** (`profile.py`, kernel with `dump_threads=2`): in the first minutes after boot `coreduetd` took 70% of a core (XNU
itself logged it as burning CPU), about 6 minutes in it was 17% and the wallpaper plug-ins and PosterBoard were the largest; after about
20 minutes all processes together took 7% of a core. The Linux threads then still took 53% of a core: the cost of hosting while idle.

`kernel.next` (CI run 46226780114) afterwards also passed the launch stress test (600 persona spawns, no panic, throwaway copy) and
booted the normal way with nothing saved into the default 2240 MB setup, home screen drawn. Not booted on saved changes.

## Hosted: the "wait_while_equals32 ... timeout" panic (2026-11-29)

Seen twice (2026-11-27, and the first boot of `kernel.next` on saved changes, about 110 s in): `wait_while_equals32 ... timeout:
12582912; current value: 0x00010000` in `task_restartable_ranges_synchronize`: one CPU waits for another to take an interrupt, with a
limit of 0.52 s. A hosted CPU takes none while it is in Linux, for as long as a disk request takes.

Reproduced on a throwaway copy by making every 100th disk request 800 ms late (`xnu.ko disk_delay_ms=800 disk_delay_every=100`, a test
switch, off by default): panic with the same message. With `ml-timeout-lock-panic=10000000000000` (10 s; **the boot-arg is in
picoseconds**, a smaller number read as ticks makes the limit a fraction of a millisecond) the same run came up to the home screen,
25 delayed requests, no panic in 3 minutes. xnu-run passes it; no new kernel is needed. xnu.ko now logs disk requests of 200 ms and
more. Inferred, not measured: that a slow request caused the two real panics (nothing logged request times then).

## Hosted: what limits Settings scrolling (2026-11-29, blur patched out, about 15 fps)

One test boot each, scripted swipes, throwaway copy.
- `backboardd`: 174% of a core (about 110 ms of CPU time a frame). Settings 34%, `coreduetd` 84% (first minutes after boot).
- GPU busy 55% of the time at its 430 MHz limit (adrenod's `drm-engine-gpu` over 20 s): about 37 ms a frame, not saturated.
- Wake-ups (`kernel.lat`, `profile.py`): a thread woken onto an idle CPU waits 28 us on average, an IPI is taken after 79 us (84% under
  30 us): the hosted wake-up path is not the limit. Threads queued for a busy CPU wait 448 us on average, 29.6 s of thread time in 40 s.
- Linux's deep idle state off (1.6-2.4 ms exit latency): 17.3 against 16.6 fps, within the spread. `performance` governor: 14.9 against
  13.8.
- SweetMetal2's in-process profiler (backboardd): of the running-state samples with a translation frame, about four in five were at
  system call returns of the pthread synchronisation calls, 9% in SweetMetal2's code, 1% in Turnip's. It counts threads that are ready
  but not yet on a CPU, so this is hand-off and queueing, not proof of kernel cost.
**Fixed: the plugin's two bound threads ran on slow cores.** SweetMetal2 binds its translation worker to XNU CPU 6 and the render
server's busiest caller to CPU 7 (`kern.sweet_bind_cpu`; the fast cores in the direct port). The hosted default `cpu_list=6,7,5,...,0`
put XNU's CPUs 6 and 7 on Linux CPUs 1 and 0, two Cortex-A55s. With XNU's CPU n on Linux CPU n (now the default for 8 CPUs), Settings
scrolling gave 20.0 and 20.1 fps (two boots; eight 5 s windows each) against 15.0 (one boot, same kernel and test); `backboardd` used
about the same share of a core, so about a quarter less CPU time a frame.

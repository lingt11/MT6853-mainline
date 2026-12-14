# Cannon CPU DVFS (external module)

Kernel prerequisites: `kernel/cannon.config` enables `CONFIG_CPU_FREQ`,
`CONFIG_CPU_FREQ_STAT`, `CONFIG_CPU_FREQ_GOV_SCHEDUTIL` (default governor
`schedutil`).

Build against the matching kernel tree:

    make -C /path/to/kernel ARCH=arm64 LLVM=1 M="$PWD" modules

Runtime for cannon (v17 image): `cannon_battery.ko` must already be loaded;
it exports `cannon_pmic_read16` / `cannon_pmic_write16` used for the MT6359P
VPROC/VSRAM voltage registers.  `ramdisk/cannon-stage2` loads
`/cannon13/cannon_cpufreq.ko`.

Details:

- Clusters: little cpus 0-5 (ARMPLL1, VPROC1/VSRAM_PROC1) and big cpus 6-7
  (ARMPLL2, VPROC2/VSRAM_PROC2).
- OPP table: vendor `B24G` (MT6853 + MT6360, CPU_LEVEL_4), 16 points per
  cluster, 500-2000 MHz little, 725-2400 MHz big.
- Clock switch: APMIXED ARM PLL CON1 PCW + CHG bit and MCUCFG CKDIV1
  post/clk divider, in the vendor split-then-merge order.
- Voltage: MT6359P buck/ldo VOSEL (ELR) registers with software VPROC/VSRAM
  tracking loop (VSRAM = VPROC + 100 mV, clamped 750-1000 mV).
  Module parameter `use_voltage=0` disables voltage changes (keeps boot
  voltage) for debugging.
- The driver registers the standard cpufreq sysfs interface
  (`/sys/devices/system/cpu/cpufreq/policy0`, `policy6`), and schedutil drives
  frequency scaling.  v24 binds passive thermal limits through soc/cool.inc.

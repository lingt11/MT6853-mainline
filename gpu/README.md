# Cannon GPU (MT6853 / Mali-G57 MC3) power and clock

`cannon_power.ko` performs the one-shot MFG preflight/power-on (SPM
MFG0/1/2/3/5 domains, BG3D gate, MFGPLL 390 MHz check).

`cannon_bind.ko` (module name remains `cannon_bind`):

- Registers the MFG power domain (`cannon,mfg-pd`) used by the gpu node
  (`power-domains`). The domain has `GENPD_FLAG_NO_STAY_ON`; Panfrost's
  runtime PM autosuspend (50 ms) triggers SPM power-off of MFG0/1/2/3/5,
  and a new GPU job powers the domains back on.
- Registers a rate-capable MFG clock on clkdev `13000000.gpu`.
  `MFGPLL` (APMIXED `0x1000c000 + 0x268/0x26c`) is set to
  `POSDIV_POWER_4` once (clock mux parked to `mfg_ref_sel` while
  rewriting CON1); subsequent rate changes use the FHCTL DVFS hopping
  sequence (PLL id 6).
- Voltage follows the vendor segment-3 table: VPROC1 buck
  (`0x172e`/DBG0 `0x1726`) and VSRAM_MD LDO (`0x1b4a`/VOSEL1
  `0x1f36`), using the PMIC exports from `cannon_battery.ko`. The GPU
  OPP table in the DTS has 37 rates, 390-950 MHz.
- `pd_off=0` module parameter disables the idle power-off path (domains
  stay on) for debugging.

The gpu device tree node must contain `operating-points-v2 = <&gpu_opp_table>`
and `power-domains = <&mfg_pd>`; both are present in
`kernel/cannon-linux-v19.dts`. Load order in the ramdisk is:
`cannon_battery.ko`, `cannon_power.ko enable=1`, `cannon_bind.ko`.

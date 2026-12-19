#!/bin/bash
set -euo pipefail
SCRIPT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)/files/usr/lib/cannon/cannon-audio"
[ -x "$SCRIPT" ] || { printf 'missing executable fixture: %s\n' "$SCRIPT" >&2; exit 1; }
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

setup() {
  CASE=$1; D=$WORK/$CASE; mkdir -p "$D/sys/module" "$D/power" "$D/snd" "$D/bin" "$D/mod/extra" "$D/cards"
  : > "$D/mod/extra/dummy"; : > "$D/mod/modules.builtin"
  for m in snd_soc_core snd_soc_mtk_common snd_soc_mt8192_afe snd_soc_mt6359 cannon_mt6359_mfd cannon_snd cannon_audio_pinmux cannon_audio_amp cannon_battery; do mkdir -p "$D/sys/module/$m"; done
  printf ' 1 [cannonmt6359   ]: cannon-mt6359 - cannon-mt6359\n' > "$D/cards/cards"
  : > "$D/snd/pcmC1D0p"
  cat > "$D/bin/modprobe" <<'EOF'
#!/bin/bash
echo "modprobe $*" >> "$MOCK_LOG"
exit 0
EOF
  cat > "$D/bin/insmod" <<'EOF'
#!/bin/bash
echo "insmod $*" >> "$MOCK_LOG"
exit 0
EOF
  chmod 755 "$D/bin/"*; : > "$D/mock.log"
}
common_env() {
  env CANNON_AUDIO_LOG="$D/audio.log" CANNON_MODBASE="$D/mod" CANNON_MODDIR="$D/mod/extra" CANNON_SYS_MODULE="$D/sys/module" CANNON_ASOUND_CARDS="$D/cards/cards" CANNON_SND_DIR="$D/snd" \
    CANNON_MODPROBE="$D/bin/modprobe" CANNON_INSMOD="$D/bin/insmod" CANNON_BATTERY_WAIT=1 CANNON_CARD_WAIT=1 MOCK_LOG="$D/mock.log" "$SCRIPT"
}
assert_contains() { grep -Fq -- "$2" "$1" || { echo "missing '$2' in $1"; cat "$1"; exit 1; }; }

echo '== audio success'
setup ok; D=$WORK/ok; common_env; assert_contains "$D/audio.log" 'card=1 playback='; assert_contains "$D/audio.log" 'pcmC1D0p ready'

echo '== missing module is fatal'
setup missing; D=$WORK/missing; rmdir "$D/sys/module/cannon_audio_amp"
cat > "$D/bin/modprobe" <<'EOF'
#!/bin/bash
echo "modprobe $*" >> "$MOCK_LOG"
exit 1
EOF
chmod 755 "$D/bin/modprobe"
if common_env; then echo 'missing module unexpectedly succeeded'; exit 1; fi
assert_contains "$D/audio.log" 'required module cannon_audio_amp missing'

echo '== PMIC timeout is fatal'
setup pmic; D=$WORK/pmic; rmdir "$D/sys/module/cannon_battery"
if common_env; then echo 'PMIC timeout unexpectedly succeeded'; exit 1; fi
assert_contains "$D/audio.log" 'PMIC cannon_battery not available'

echo '== card timeout is fatal'
setup card; D=$WORK/card; : > "$D/cards/cards"; rm -f "$D/snd/pcmC1D0p"
if common_env; then echo 'card timeout unexpectedly succeeded'; exit 1; fi
assert_contains "$D/audio.log" 'ALSA card cannonmt6359 not available'

echo 'cannon-audio mock tests ok'

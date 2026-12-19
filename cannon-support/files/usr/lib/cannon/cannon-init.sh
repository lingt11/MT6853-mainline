#!/bin/sh
# Bounded startup fallback for the legacy HTTP Date clock. No permanent loop.
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
LOG=/var/log/boot.log
log(){ echo "$(date '+%F %T') $*" >>"$LOG"; }
sync_time(){
    [ "$(date -u +%Y)" -ge 2025 ] && return 0
    for u in http://192.168.200.1 http://connect.rom.miui.com/generate_204; do
        h=$(curl -sI -m 5 "$u" 2>/dev/null | sed -n 's/^[Dd]ate: *//p' | head -1 | tr -d '\r')
        [ -n "$h" ] || continue
        iso=$(echo "$h" | awk -F'[, ]+' '{m=$3; split("Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec",M," "); for(i=1;i<=12;i++) if(M[i]==m) mm=i; printf "%04d-%02d-%02d %s", $4, mm, $2, $5}')
        [ -n "$iso" ] || continue
        candidate=$(date -u -d "$iso" +%s 2>/dev/null) || continue
        case "$candidate" in ''|*[!0-9]*) continue ;; esac
        # Same validity window as the RTC helper: reject stale cached dates.
        [ "$candidate" -ge 1735689600 ] && [ "$candidate" -lt 3976214400 ] || continue
        if date -u -s "@$candidate" >/dev/null 2>&1; then
            log "校时完成(HTTP Date): $(date -u +'%F %T') UTC"
            return 0
        fi
    done
    return 1
}

if [ "$(date -u +%Y)" -ge 2025 ]; then
    log 'system time already valid; HTTP Date fallback skipped'
    exit 0
fi
i=0
while [ "$i" -lt 4 ]; do
    if sync_time; then exit 0; fi
    i=$((i+1))
    [ "$i" -lt 4 ] && sleep 5
done
log 'HTTP Date fallback timed out; leaving time to network NTP'
exit 0

#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
set -euo pipefail

data=${RAIDERSMP_DATA:-/data}
config=$data/server.toml
uid=${PUID:-10001}
gid=${PGID:-10001}

fail() {
  printf 'raidersmp: %s\n' "$*" >&2
  exit 1
}

[[ $uid =~ ^[0-9]+$ ]] || fail "PUID must be a number"
[[ $gid =~ ^[0-9]+$ ]] || fail "PGID must be a number"

run=()
if [ "$(id -u)" -eq 0 ]; then
  mkdir -p "$data"
  find "$data" \( ! -user "$uid" -o ! -group "$gid" \) -exec chown -h "$uid:$gid" {} +
  run=(setpriv --reuid="$uid" --regid="$gid" --clear-groups --)
fi

if [ $# -gt 0 ]; then
  exec "${run[@]}" "$@"
fi

case ${RAIDERSMP_ANNOUNCE:-false} in
  [Tt]rue) beholder=${RAIDERSMP_BEHOLDER:-https://beholder.infinitymp.dev} ;;
  [Ff]alse) beholder=none ;;
  *) fail "RAIDERSMP_ANNOUNCE must be true or false" ;;
esac

privacy=none
if [ -s "$data/privacy.md" ]; then
  privacy=privacy.md
fi

if [ -n "${RAIDERSMP_DOMAIN:-}" ]; then
  export RAIDERSMP_ENDPOINT=${RAIDERSMP_ENDPOINT:-https://$RAIDERSMP_DOMAIN}
  export RAIDERSMP_SEAT_BIND=${RAIDERSMP_SEAT_BIND:-127.0.0.1:7000}
fi
export RAIDERSMP_SEAT_BIND=${RAIDERSMP_SEAT_BIND:-0.0.0.0:7000}
export RAIDERSMP_ENDPOINT=${RAIDERSMP_ENDPOINT:-none}
export RAIDERSMP_IDENTITY=${RAIDERSMP_IDENTITY:-none}

# Regenerates server.toml from env/host.toml and merges $data/server.local.toml on every start.
"${run[@]}" server host --init-only --data "$data" \
  --beholder "$beholder" --region "${RAIDERSMP_REGION:-none}" --privacy "$privacy"

"${run[@]}" server seat "$config" &
"${run[@]}" server lobby "$config" &
wait -n

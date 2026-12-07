#!/usr/bin/env bash
# Single entry point: host tests, web tests, firmware matrix, budgets, layers.
# Exits non-zero when any step fails. Run from anywhere.
set -u
cd "$(dirname "$0")/.." || exit 1

command -v pio >/dev/null 2>&1 || export PATH="$HOME/.platformio/penv/bin:$PATH"
ENVS="atoms3 atoms3-nobsec atoms3-env4"
failed=0

step() {
  local name=$1
  shift
  echo "==> $name"
  if "$@"; then
    echo "<== $name: ok"
  else
    echo "<== $name: FAILED"
    failed=1
  fi
}

# Platform components must not include or require product components.
# Layer = first word of components/<name>/README.md.
check_layers() {
  local rc=0 dir name first layer products="" platforms="" alt hits
  for dir in components/*/; do
    name=$(basename "$dir")
    first=$(head -n1 "$dir/README.md" 2>/dev/null)
    if [[ $first =~ ^(platform|product)([^[:alnum:]_]|$) ]]; then
      layer=${BASH_REMATCH[1]}
    else
      echo "$name: README.md line 1 must start with 'platform' or 'product'"
      rc=1
      continue
    fi
    if [ "$layer" = product ]; then
      products="$products $name"
    else
      platforms="$platforms $name"
    fi
  done
  alt=$(echo $products | tr ' ' '|')
  for name in $platforms; do
    dir=components/$name
    hits=$(grep -rnE "#[[:space:]]*include[[:space:]]*[<\"]e4m/($alt)/" \
             "$dir/include" "$dir/core" "$dir/src" 2>/dev/null)
    hits="$hits$(grep -nwE "$alt" "$dir/CMakeLists.txt" 2>/dev/null)"
    if [ -n "$hits" ]; then
      echo "platform component '$name' depends on a product component:"
      echo "$hits"
      rc=1
    fi
  done
  echo "platform:$platforms"
  echo "product: $products"
  return $rc
}

# A boot where every component subscribes (a pending-verify image adds the
# OTA pair) must leave kMinSubscriberHeadroom free slots in the bus table:
# a failed subscribe halts the boot and the bootloader rolls the image back.
# Each bus::subscribe( call site runs at most once per boot (never in a loop).
check_bus_capacity() {
  local root=${1:-.} hdr cap margin sites
  hdr=$root/components/app_events/include/e4m/bus_capacity.hpp
  cap=$(sed -n 's/.*kSubscriberCapacity = \([0-9][0-9]*\);.*/\1/p' "$hdr")
  margin=$(sed -n 's/.*kMinSubscriberHeadroom = \([0-9][0-9]*\);.*/\1/p' "$hdr")
  if [ -z "$cap" ] || [ -z "$margin" ]; then
    echo "cannot read kSubscriberCapacity / kMinSubscriberHeadroom from $hdr"
    return 1
  fi
  sites=$(grep -rhE 'bus::subscribe\(' "$root/components" "$root/main" \
            --include='*.cpp' --include='*.hpp' |
          grep -vE '^[[:space:]]*//' | grep -oE 'bus::subscribe\(' | wc -l)
  sites=$((sites + 0))
  echo "bus::subscribe call sites: $sites, capacity: $cap, margin: $margin"
  if [ "$sites" -gt $((cap - margin)) ]; then
    echo "worst-case subscribers $sites exceed capacity $cap minus margin" \
         "$margin: raise kSubscriberCapacity in $hdr"
    return 1
  fi
}

# The firmware blob, built once so the host tests can open the real file.
web_blob() {
  python3 tools/build_web.py --out build/web --pack build/web/web.bin \
    >/dev/null || return 1
  export E4M_WEB_BLOB="$PWD/build/web/web.bin"
}

# Every shipped language: key coverage, placeholders, length limits, and a
# bundle build within the size budget (cheap, no firmware build).
i18n_all() {
  python3 tools/check_i18n.py || return 1
  local f l out rc=0
  for f in web/i18n/*.json; do
    l=$(basename "$f" .json)
    out="build/web-i18n/$l"
    python3 tools/build_web.py --lang "$l" --out "$out" >/dev/null \
      || { echo "bundle build failed for language $l"; rc=1; }
  done
  return $rc
}

# Python 3.12+ exits 5 when discovery finds no tests; that is fine here.
web_tests() {
  python3 -m unittest discover test/web
  local rc=$?
  if [ $rc -ne 0 ] && [ $rc -ne 5 ]; then return 1; fi
  if command -v node >/dev/null 2>&1; then node --test test/web; else true; fi
}

firmware_builds() {
  local args="" e
  for e in $ENVS; do args="$args -e $e"; done
  # shellcheck disable=SC2086
  pio run $args
}

step "layer dependencies" check_layers
step "bus subscriber capacity" check_bus_capacity
step "web blob (tools/build_web.py --pack)" web_blob
step "host tests (pio test -e native)" pio test -e native
step "i18n: validate and build every language" i18n_all
step "web tests (python unittest)" web_tests
step "firmware builds ($ENVS)" firmware_builds
# shellcheck disable=SC2086
step "image size vs OTA slot" python3 tools/size_report.py $ENVS

if [ $failed -ne 0 ]; then
  echo "CHECK FAILED"
  exit 1
fi
echo "CHECK OK"

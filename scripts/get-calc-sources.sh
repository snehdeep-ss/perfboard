#!/usr/bin/env bash
# Fetch the documents the calculators cite (SK-T2, the SK plan's Q4 a) into build/calc-sources/ and check each one's
# sha256. The list and the page behind every number are in docs/research/calc-sources/README.md; the files are vendor
# documents, so they are never committed. Downloads only what is missing or wrong; a changed file is refused (the
# vendor moved or revised it: read it again and update the manifest). A server that refuses scripts (st.com) is
# marked "hand": the script says where to save that file and checks it, but never downloads it.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEST="$ROOT/build/calc-sources"
# name, sha256, how (fetch or hand), URL (one line each).
SOURCES="
an2867-rev25.pdf cc868fd2b301d422bb4f58c11c8d9f7214037ae4414a2da56ab9c55f78b5d578 hand https://www.st.com/resource/en/application_note/an2867-oscillator-design-guide-for-stm32-microcontrollers-stmicroelectronics.pdf
an2867-rev10-raltron.pdf 93cd3c281d6e1a7b471cdb94d46d9c4e31528d2d79d1a317428272b61b72f0e2 fetch https://www.raltron.com/webproducts/technical/technical_notes/Oscillator-design-guide-for-STM8S-STM8A-and-STM32-microcontrollers-ST-MICRO-1.pdf
swra478.pdf 893a09d7e1b32f348dd2c0a68d4676e3f09e9e6ec86ad5c32be129843937c3f7 fetch https://www.ti.com/lit/pdf/swra478
swra349.pdf adbc6c86ed9fdb2cbf159e57e2c61e76fd7ef43ac6ee7ae5c6bbe75f3a18ea88 fetch https://www.ti.com/lit/pdf/swra349
sbva027.pdf 09ab8a59fea1327f26acd32b244d03186e687c222cbc4a17a36aadb48fd88611 fetch https://www.ti.com/lit/pdf/sbva027
lm26420.pdf 691d0f33d437be9fd525d4a974bf5ab38705b927df95740fffc93b5b199ec21d fetch https://www.ti.com/lit/ds/symlink/lm26420.pdf
snva951.pdf de9a25c2e8d9d46b3ae593c71cbcf6cebfc81b5a86fad15b0a422a48e621d36b fetch https://www.ti.com/lit/pdf/snva951
pcbtempr.pdf 167b702e1ebe1e2473d7e330b1af0bb7aefcda5c498141148d262d0cb3463f84 fetch https://mathscinotes.com/wp-content/uploads/2016/06/pcbtempr.pdf
nina-b4-sim.pdf 8ac3121a4052c36ec5fb62c99b1097b7a19014a4f94dfad467cfe4ea7f9a7a9c fetch https://content.u-blox.com/sites/default/files/NINA-B4_SIM_UBX-19052230.pdf
snva021.pdf b094d3c5a7b7cdd9dbe58da06b9127970fe596643123d6663f30313ebc57ce73 fetch https://www.ti.com/lit/pdf/snva021
snva054.pdf 2ddd88ce573c9a68a0b171ac18de40c3e32870b0711cc2502795c1837e99e35c fetch https://www.ti.com/lit/pdf/snva054
szza009.pdf 317f4cb67ff85ae16c769592cabc0128e69f1eaff6a98747ef77be217564e6d2 fetch https://www.ti.com/lit/pdf/szza009
"
mkdir -p "$DEST"
failed=0
tmp=""
trap 'rm -f "$tmp"' EXIT
while read -r name sha how url; do
  [ -n "$name" ] || continue
  file="$DEST/$name"
  if [ -f "$file" ] && [ "$(sha256sum "$file" | cut -d' ' -f1)" = "$sha" ]; then
    echo "get-calc-sources: $name ok"
    continue
  fi
  if [ "$how" = hand ]; then
    # Never deleted: a person saved it. A new hash means the vendor revised it.
    if [ -f "$file" ]; then
      echo "get-calc-sources: $name: sha256 $(sha256sum "$file" | cut -d' ' -f1), pinned $sha: a new revision? read it again, then update the manifest" >&2
    else
      echo "get-calc-sources: $name: download it by hand in a browser (the server refuses scripts) from $url and save it as $file" >&2
    fi
    failed=1; continue
  fi
  tmp="$(mktemp "$DEST/$name.XXXXXX")"
  if ! curl -fsSL --max-time 120 -o "$tmp" "$url"; then
    echo "get-calc-sources: $name: download failed ($url)" >&2
    rm -f "$tmp"; failed=1; continue
  fi
  got="$(sha256sum "$tmp" | cut -d' ' -f1)"
  if [ "$got" != "$sha" ]; then
    echo "get-calc-sources: $name: sha256 $got, pinned $sha: refusing it (read it again, then update the manifest)" >&2
    rm -f "$tmp" "$file"; failed=1; continue  # no wrong copy left behind
  fi
  chmod 644 "$tmp"
  mv "$tmp" "$file"
  echo "get-calc-sources: $name fetched"
done <<< "$SOURCES"
exit "$failed"

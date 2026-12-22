#!/usr/bin/env bash
# Build Seaman PC: recompile the disc's 1ST_READ.BIN to C (only changed files are compiled again),
# compile the runtime, link. Needs disc/1ST_READ.BIN (tools/gdiextract.py makes disc/ from the image).
#   ./build.sh            -> build/Seaman.exe + SDL3.dll
#   LOCAL=1 ./build.sh    -> seaman.exe with the extras in local/ (not part of the project)
set -e
cd "$(dirname "$0")"
DISC=disc; [ -f disc/1ST_READ.BIN ] || DISC=../disc
[ -f "$DISC/1ST_READ.BIN" ] || { echo "disc/1ST_READ.BIN is missing: python tools/gdiextract.py \"Seaman (USA).gdi\" disc"; exit 1; }
SDL="${SDL:-/c/msys64/mingw64}"
J=$(( $(nproc) / 2 ))
CFLAGS="-O2 -fno-strict-aliasing -w -DSH4_TRACE -Ish4 -Isrc -Igen -I$SDL/include"
mkdir -p gen gen_new obj build

python -I sh4/recompsh4.py "$DISC/1ST_READ.BIN" gen_new --names names/functions.txt \
    --seeds names/seeds.txt --replace replace.txt --emit-replaced | tail -1
for f in gen_new/*; do
  b=$(basename "$f")
  cmp -s "$f" "gen/$b" || cp "$f" "gen/$b"
done
python -I patches.py gen gen/patched.c.new
cmp -s gen/patched.c.new gen/patched.c || cp gen/patched.c.new gen/patched.c
rm gen/patched.c.new

srcs=(gen/*.c sh4/sh4rt.c src/*.c)
OUT="${OUT:-build/Seaman.exe}"
if [ -n "$LOCAL" ]; then srcs+=(local/*.c); OUT="${OUT_LOCAL:-seaman.exe}"; fi
objs=()
for f in "${srcs[@]}"; do objs+=("obj/$(basename "${f%.c}").o"); done
for f in "${srcs[@]}"; do
  o="obj/$(basename "${f%.c}").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || { [[ "$f" == gen/* ]] && [ gen/sh4_funcs.h -nt "$o" ]; } || [ src/hle.h -nt "$o" ] || [ sh4/sh4rt.h -nt "$o" ]; then
    echo "$f -> $o"
  fi
done | xargs -r -P "$J" -L1 sh -c 'gcc '"$CFLAGS"' -c "$0" -o "$2"' 2>&1 | grep -v "^$" | head -40 || true
for f in "${srcs[@]}"; do
  o="obj/$(basename "${f%.c}").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then echo "build failed: $f"; exit 1; fi
done
windres seaman.rc -O coff -o obj/seaman_res.o || { echo "build failed: resources"; exit 1; }
gcc -s -mwindows -o "$OUT" "${objs[@]}" obj/seaman_res.o "$SDL/lib/libSDL3.dll.a" -lopengl32 -lcomctl32 -lcomdlg32 -lole32 -luuid -lm
cp -u "$SDL/bin/SDL3.dll" "$(dirname "$OUT")/"
echo "built $OUT"

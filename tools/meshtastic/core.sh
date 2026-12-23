#!/usr/bin/env bash
# The message core in src/modules/mesh/meshtastic/core is NightSignal's lib/cpcore at the commit in ../UPSTREAM, plus
# ../core.patch (this port's few changes) and core/scratch.{h,cpp} (this port's own). See docs/UPSTREAM.md.
#   tools/meshtastic/core.sh check <nightsignal clone>            is that so? (changes nothing)
#   tools/meshtastic/core.sh news  <nightsignal clone> [commit]   what is new there since UPSTREAM (changes nothing)
#   tools/meshtastic/core.sh take  <nightsignal clone> [commit]   copy the core of that commit in, with the patch
#   tools/meshtastic/core.sh patch <nightsignal clone>            write core.patch anew, after the core was changed here
# [commit]: origin/main if left out. The clone is only read: fetch in it first.
set -euo pipefail
cd "$(dirname "$0")/../.."
MOD=src/modules/mesh/meshtastic; CORE=$MOD/core
CMD="${1:-}"; NS="${2:-}"; REF="${3:-origin/main}"
[ -n "$CMD" ] && git -C "${NS:-/nonexistent}" rev-parse --git-dir > /dev/null 2>&1 || { sed -n '2,9p' "$0"; exit 2; }
WAS="$(cat $MOD/UPSTREAM)"
FILES="$(cd $CORE && ls | grep -v '^scratch\.')"
TMP="$(mktemp -d)"; trap 'rm -rf "${TMP:?}"' EXIT
out() {   # out <commit> <folder>: NightSignal's files as they are there
  mkdir -p "$2"
  for f in $FILES; do git -C "$NS" show "$1:lib/cpcore/$f" > "$2/$f" || { echo "NightSignal has no lib/cpcore/$f at $1" >&2; exit 1; }; done
}
# What the adapter was written from: NightSignal's own hooks around the core.
HOOKS="src/mtapp.cpp src/mtapp.h src/meshapp.cpp src/lora.cpp src/older.cpp src/cardfile.cpp"
TESTS="tools/mt_relay_stress.sh tools/mt_relay_stress.cpp tools/mt_dm_model.sh tools/mt_dm_model.cpp tools/crosscheck.py tools/crosscheck_host.cpp tools/pki_check tools/mt_phone_check"
case "$CMD" in
check)
  out "$WAS" "$TMP/core"
  patch -s -d "$TMP" -p1 < $MOD/core.patch
  rm -f "$TMP"/core/*.orig                          # (left by patch where lines have moved)
  cp $CORE/scratch.h $CORE/scratch.cpp "$TMP/core/"
  diff -r "$TMP/core" $CORE || { echo "NOT the same: lines with > are only here (then: core.sh patch)"; exit 1; }
  echo "core = NightSignal ${WAS:0:7} + core.patch" ;;
news)
  echo "The core here is NightSignal's at $(git -C "$NS" log -1 --format='%h, %cs: %s' "$WAS")"
  echo; echo "Commits since then, up to $REF, that touch the core, what the adapter follows, or the tests:"
  # shellcheck disable=SC2086
  git -C "$NS" log --reverse --stat=100 --format='%n%h  %cs  %s' "$WAS..$REF" -- $(printf 'lib/cpcore/%s ' $FILES) $HOOKS $TESTS ;;
take)
  [ -z "$(git status --porcelain -- $CORE $MOD/UPSTREAM $MOD/core.patch)" ] || { echo "commit or undo the changes in $CORE first" >&2; exit 1; }
  NEW="$(git -C "$NS" rev-parse --verify "$REF^{commit}")"
  out "$NEW" "$TMP/core"
  # Nothing here is touched unless the patch fits.
  patch -d "$TMP" -p1 < $MOD/core.patch || { echo "core.patch does not fit $NEW: nothing was changed here. See docs/UPSTREAM.md" >&2; exit 1; }
  for f in $FILES; do cp "$TMP/core/$f" "$CORE/$f"; done
  echo "$NEW" > $MOD/UPSTREAM
  echo "The core is now NightSignal's at ${NEW:0:7}. Still to do, in docs/UPSTREAM.md: the hooks, the tests, the build."
  echo; echo "Files the core includes that are not here (copy them in by hand):"
  { grep -ho '^#include "[^"]*"' $CORE/*.cpp $CORE/*.h | cut -d'"' -f2 | sort -u | while read -r h; do [ -f "$CORE/$h" ] || echo "  $h"; done; } || true
  echo; echo "Variables in functions that would stay in memory for good (MT_WORK instead, then core.sh patch):"
  grep -nE '^ +static [A-Za-z_]' $CORE/*.cpp | grep -vE 'static (inline |const |constexpr |_Static)|static_assert|\) *(const)? *\{' || echo "  none" ;;
patch)
  out "$WAS" "$TMP/a/core"; mkdir -p "$TMP/b/core"
  for f in $FILES; do cp "$CORE/$f" "$TMP/b/core/$f"; done
  { cd "$TMP" && diff -U3 -r a b || true; } | sed -E 's/^(---|\+\+\+) ([^	]*).*/\1 \2/' | sed '/^diff /d' > "$TMP/new.patch"
  cp "$TMP/new.patch" $MOD/core.patch
  echo "$MOD/core.patch: $(grep -c '^[+-][^+-]' $MOD/core.patch) lines changed" ;;
*) sed -n '2,9p' "$0"; exit 2 ;;
esac

#!/bin/bash
# Definition-of-done checks (SPEC 14): build (warnings are errors), unit tests, pluginval 10 on the
# VST3 (and the AU with --full), auval and the VST3 / AU null test (--full). Stops at the first failure.
# Usage: tools/verify.sh [--full | --exp]      (quit Ableton Live first: the build replaces the installed plug-in)
#
# --exp (EXP-03) checks both plug-ins of the experimental tree (CMakeLists.txt adds VibeForgeExp), production "Prismatic
# Forge" (Vfg1) and "Prismatic Forge Exp" (VfgX); every EXP item passes it. Each line starts with the seconds since start.
#  - Vfg1 is built into $BUILD/VibeForge_artefacts and never installed (CMakeLists.txt, VIBEFORGE_EXPERIMENTAL_TREE): the
#    "Prismatic Forge" slot in ~/Library keeps main's build for the maintainer's sets. The build is refused if a *.ninja file would
#    copy Vfg1 there, or if the slot already holds an experimental build, and the slot's fingerprint is compared before
#    and after the run, also when a step fails.
#  - An AU host finds an AU by its codes in the system's registry, not by its path, and the registry knows only the
#    installed Vfg1 (main's). So Vfg1's AU (pluginval, auval, null test) runs on main only, on main's code; VfgX has its
#    own slot.
#  - Where Vfg1 may differ from main, it is listed: renders of main's saved sets in Tests/fixtures/sets/known_differences.json
#    (EXP-02's Sets test), and every file it is built from (sources and headers) that is new or changed since main in
#    tools/exp_known_gaps.json. An unlisted render or file fails. Behaviour no saved set reaches and no file list shows
#    (the editor, RSS, the MIDI out with the Vibe page open) is not measured.
# On main (no Exp target) --exp is --full plus the saved sets and a check that the installed plug-in is the one built.
set -euo pipefail
cd "$(dirname "$0")/.."
BUILD=${BUILD:-build-dev}
LOGS="$BUILD/verify"
mkdir -p "$LOGS"
VST3="$HOME/Library/Audio/Plug-Ins/VST3/Prismatic Forge.vst3"
AU="$HOME/Library/Audio/Plug-Ins/Components/Prismatic Forge.component"
PV=tools/pluginval.app/Contents/MacOS/pluginval
MODE=${1:-}
START=$SECONDS
EXP_TREE=0
grep -Eq '^juce_add_plugin\(VibeForgeExp|^set\(VIBEFORGE_EXPERIMENTAL_TREE TRUE\)' CMakeLists.txt && EXP_TREE=1

step() {
    if [[ "$MODE" == "--exp" ]]; then printf '%5ss  ' "$((SECONDS - START))"; fi
    printf '%-28s' "$1"
}
ok() { echo "ok"; }
# A failed step's log is kept (the next run overwrites the others): pluginval prints its random seed, so a rare
# fuzz failure can be replayed with --seed.
keep() { cp "$1" "$LOGS/failed-$(date +%Y%m%d-%H%M%S)-$(basename "$1")"; }

if [[ $EXP_TREE == 1 && "$MODE" != "--exp" ]]; then
    echo "This tree also builds Prismatic Forge Exp and never installs its production build, so the installed"
    echo "\"Prismatic Forge\" is main's and would be validated instead of this build. Use tools/verify.sh --exp."
    exit 1
fi

# --- --exp helpers -------------------------------------------------------------------------------------------------
EXP_VST3="$HOME/Library/Audio/Plug-Ins/VST3/Prismatic Forge Exp.vst3"
EXP_AU="$HOME/Library/Audio/Plug-Ins/Components/Prismatic Forge Exp.component"
ART="$BUILD/VibeForge_artefacts/Release"
EXP_ART="$BUILD/VibeForgeExp_artefacts/Release"
NOT_YET="main checks main's; this tree's is first checked once installed (phase 7)"

# A bundle's files and their contents (one digest), and when the bundle was last written.
fingerprint() {
    if [[ ! -d "$1" ]]; then echo "missing"; return; fi
    printf '%s, written %s' "$(cd "$1" && find . \( -type f -o -type l \) -print0 | sort -z | xargs -0 shasum | shasum | cut -c1-16)" \
        "$(stat -f '%Sm' -t '%Y-%m-%d %H:%M:%S' "$1")"
}

slot_check() {
    local vst3 au
    vst3=$(fingerprint "$VST3"); au=$(fingerprint "$AU")
    step "production slot (after)"
    if [[ "$vst3" == "$SLOT_VST3" && "$au" == "$SLOT_AU" ]]; then
        echo "untouched"
    else
        echo "CHANGED: VST3 $SLOT_VST3 -> $vst3; AU $SLOT_AU -> $au"
        return 1
    fi
}

# The installed bundle ($2) holds the executable just built ($1): the checks below validate this build.
same_binary() {
    if ! cmp -s "$1/Contents/MacOS/$3" "$2/Contents/MacOS/$3"; then
        echo "FAILED: $2 is not the bundle just built ($1)."
        echo "Delete $1 and run again: the build relinks it and copies it (another worktree's build may have replaced it)"; exit 1
    fi
}

skip() { step "$1"; echo "skipped: $2"; }

validate() {   # label, bundle, log name
    step "$1"
    "$PV" --strictness-level 10 --validate-in-process "$2" > "$LOGS/$3.log" 2>&1 || { echo "FAILED"; keep "$LOGS/$3.log"; tail -20 "$LOGS/$3.log"; exit 1; }
    echo "ok (${2/#$HOME/~})"
}

auval_step() {   # label, subtype, log name
    step "$1"
    auval -v aumu "$2" Vbfg > "$LOGS/$3.log" 2>&1 || { echo "FAILED"; keep "$LOGS/$3.log"; tail -20 "$LOGS/$3.log"; exit 1; }
    ok
}

null_step() {   # label, VST3, AU, log name
    step "$1"
    "./$BUILD/VibeForgeNullTest_artefacts/Release/VibeForgeNullTest" "$2" "$3" > "$LOGS/$4.log" 2>&1 || { echo "FAILED"; cat "$LOGS/$4.log"; exit 1; }
    ok
    sed 's/^/        /' "$LOGS/$4.log"
}

# EXP-02's Sets test ran with the unit tests: report what it found and that it saw every listed difference.
sets_check() {
    local summary listed seen
    step "saved sets (EXP-02)"
    summary=$(grep -Eo '[0-9]+ renders and [0-9]+ round trips: .*' "$LOGS/tests.log" | tail -1 || true)
    if [[ -z "$summary" ]]; then echo "FAILED: the Sets test did not run (no summary in $LOGS/tests.log)"; exit 1; fi
    listed=$(jq '.differences | length' Tests/fixtures/sets/known_differences.json)
    seen=$(grep -c '^known difference ' "$LOGS/tests.log" || true)
    if [[ "$seen" != "$listed" ]]; then
        echo "FAILED: known_differences.json lists $listed, the Sets test reported $seen"; exit 1
    fi
    echo "ok ($summary)"
    grep '^known difference ' "$LOGS/tests.log" | sed 's/^/        /' || true
}

# Every file Vfg1 is built from (ninja's deps of its objects: the sources and every header they include), CMakeLists.txt and
# Resources/ (embedded), that is new or changed since main (git merge-base main HEAD; the working tree, untracked files
# included), against tools/exp_known_gaps.json: each must fall under an entry's prefix, and each entry must cover exactly
# its "files" count (a new file under a listed prefix fails too).
production_diff() {
    local base root ninja_bin total prefix count item reason n f p covered failed=0
    local prefixes=() unlisted=() report=()
    step "Vfg1 vs main (EXP-07)"
    base=$(git merge-base main HEAD 2>/dev/null || git merge-base origin/main HEAD 2>/dev/null) \
        || { echo "FAILED: no main branch to compare with"; exit 1; }
    root="$(git rev-parse --show-toplevel)/"
    ninja_bin=$(sed -n 's/^CMAKE_MAKE_PROGRAM:[A-Z]*=//p' "$BUILD/CMakeCache.txt")
    jq -r '.[] | (.output // "") | select(test("/CMakeFiles/VibeForge(_VST3|_AU)?\\.dir/")) | sub("^.*?/CMakeFiles/"; "CMakeFiles/")' \
        "$BUILD/compile_commands.json" > "$LOGS/vfg1-objects.txt"
    xargs "${ninja_bin:-ninja}" -C "$BUILD" -t deps < "$LOGS/vfg1-objects.txt" > "$LOGS/vfg1-deps.txt" \
        || { echo "FAILED: ninja -t deps"; exit 1; }
    { awk -v r="$root" 'substr($0, 1, 4) == "    " && index(substr($0, 5), r) == 1 { print substr($0, 5 + length(r)) }' "$LOGS/vfg1-deps.txt"
      echo CMakeLists.txt; git ls-files Resources; } | sort -u > "$LOGS/vfg1-inputs.txt"
    git ls-files --cached --others --exclude-standard | sort > "$LOGS/tree-head.txt"
    comm -12 "$LOGS/vfg1-inputs.txt" "$LOGS/tree-head.txt" > "$LOGS/vfg1-files.txt"
    if ! grep -qx 'Source/PluginProcessor.cpp' "$LOGS/vfg1-files.txt" || ! grep -qx 'Source/PluginProcessor.h' "$LOGS/vfg1-files.txt"; then
        echo "FAILED: could not read Vfg1's files ($LOGS/vfg1-files.txt has no Source/PluginProcessor.*)"; exit 1
    fi
    git ls-tree -r --name-only "$base" | sort > "$LOGS/tree-main.txt"
    git diff --name-only "$base" | sort > "$LOGS/changed-since-main.txt"
    { comm -23 "$LOGS/vfg1-files.txt" "$LOGS/tree-main.txt"; comm -12 "$LOGS/vfg1-files.txt" "$LOGS/changed-since-main.txt"; } \
        | sort -u > "$LOGS/vfg1-not-main.txt"
    total=$(wc -l < "$LOGS/vfg1-not-main.txt" | tr -d ' ')
    while IFS=$'\t' read -r prefix count item reason; do
        prefixes+=("$prefix")
        n=0
        while read -r f; do [[ "$f" == "$prefix"* ]] && n=$((n + 1)); done < "$LOGS/vfg1-not-main.txt"
        if [[ $n == 0 ]]; then
            report+=("CLOSED ($item): $prefix covers no file any more: remove it from tools/exp_known_gaps.json"); failed=1
        elif [[ $n != "$count" ]]; then
            report+=("COUNT ($item): $prefix now covers $n files, tools/exp_known_gaps.json says $count: check them, update it"); failed=1
        else
            report+=("known ($item): $prefix ($n) $reason")
        fi
    done < <(jq -r '.files[] | [.prefix, (.files | tostring), .item, .reason] | @tsv' tools/exp_known_gaps.json)
    while read -r f; do
        covered=0
        for p in ${prefixes[@]+"${prefixes[@]}"}; do [[ "$f" == "$p"* ]] && covered=1; done
        if [[ $covered == 0 ]]; then unlisted+=("$f"); fi
    done < "$LOGS/vfg1-not-main.txt"
    if [[ ${#unlisted[@]} -gt 0 ]]; then
        failed=1
        for f in "${unlisted[@]}"; do report+=("NOT LISTED: Vfg1 is built from $f, which differs from main"); done
    fi
    if [[ $failed == 1 ]]; then echo "FAILED"
    else echo "ok ($total of its $(wc -l < "$LOGS/vfg1-files.txt" | tr -d ' ') files differ from main, all listed)"; fi
    if [[ ${#report[@]} -gt 0 ]]; then printf '        %s\n' "${report[@]}"; fi
    jq -r '.unmeasured[] | "        known, not measured here (\(.item)): \(.what) [\(.source)]"' tools/exp_known_gaps.json
    if [[ $failed == 1 ]]; then exit 1; fi
}

# Strings only experimental's production build has (its loop engine and panel, its vocal studio). The slot is fingerprinted
# as the baseline, so it must not hold such a build already (a build folder configured before EXP-03 still installs one).
slot_markers() {
    local b hits=""
    for b in "$VST3/Contents/MacOS/Prismatic Forge" "$AU/Contents/MacOS/Prismatic Forge"; do
        if [[ -f "$b" ]] && LC_ALL=C grep -qaE 'PrismaticLoopEngine|PrismaticPylonPanel|Vocal Hook Studio' "$b"; then hits+=" ${b/#$HOME/~}"; fi
    done
    echo "$hits"
}

if [[ "$MODE" == "--exp" ]]; then
    echo "verify --exp on $(git rev-parse --abbrev-ref HEAD) $(git rev-parse --short HEAD):" \
         "$(if [[ $EXP_TREE == 1 ]]; then echo "experimental tree, Vfg1 + VfgX"; else echo "no Exp target (main), Vfg1 only"; fi)"
    if pgrep -qf 'Ableton Live 12 Suite.app/Contents/MacOS/Live|Logic Pro( X)?\.app/Contents/MacOS/'; then
        echo "Live or Logic is running: quit it first (the build replaces installed plug-ins)"; exit 1
    fi
    if [[ $EXP_TREE == 1 ]]; then
        SLOT_VST3=$(fingerprint "$VST3"); SLOT_AU=$(fingerprint "$AU")
        step "production slot (before)"
        markers=$(slot_markers)
        if [[ -n "$markers" ]]; then
            echo "FAILED: the slot holds an experimental production build already:$markers"
            echo "Reinstall main's (tools/verify.sh --full on main), then run again"; exit 1
        fi
        echo "VST3 $SLOT_VST3; AU $SLOT_AU"
        trap 'status=$?; slot_check || status=1; exit $status' EXIT
        step "configure"
        if [[ -f "$BUILD/CMakeCache.txt" ]]; then cmake -S . -B "$BUILD" > "$LOGS/configure.log" 2>&1
        else cmake -S . -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$LOGS/configure.log" 2>&1; fi \
            || { echo "FAILED"; tail -20 "$LOGS/configure.log"; exit 1; }
        if [[ ! -f "$BUILD/build.ninja" ]]; then
            echo "REFUSED: --exp needs a Ninja build folder (it reads build.ninja to keep Vfg1 out of the slot)"; exit 1
        fi
        # JUCE's copy step: cmake "-Dsrc=<bundle>" -Ddest=<Plug-Ins folder> -P copyDir.cmake (signing has no -Ddest).
        # CMakeLists.txt already stops at configure if VibeForge copies; this is the second lock.
        if grep -Eqs '/VibeForge_artefacts/[^&]*-Ddest=' "$BUILD"/*.ninja; then
            echo "REFUSED: the build would copy this tree's Vfg1 into the \"Prismatic Forge\" slot"
            echo "(COPY_PLUGIN_AFTER_BUILD on VibeForge; CMakeLists.txt's VIBEFORGE_EXPERIMENTAL_TREE keeps it off)"; exit 1
        fi
        echo "ok (Vfg1 builds into $ART only)"
    fi
fi

step "build"
if ! cmake --build "$BUILD" > "$LOGS/build.log" 2>&1; then
    echo "FAILED"; grep -E "error:" "$LOGS/build.log" | head -20; exit 1
fi
if grep -q "warning:" "$LOGS/build.log"; then
    echo "FAILED (warnings)"; grep "warning:" "$LOGS/build.log" | head -20; exit 1
fi
ok

if [[ "$MODE" == "--exp" ]]; then
    step "built bundles"
    if [[ $EXP_TREE == 1 ]]; then
        for b in "$ART/VST3/Prismatic Forge.vst3" "$ART/AU/Prismatic Forge.component"; do
            if [[ ! -d "$b" ]]; then echo "FAILED: no $b"; exit 1; fi
        done
        same_binary "$EXP_ART/VST3/Prismatic Forge Exp.vst3" "$EXP_VST3" "Prismatic Forge Exp"
        same_binary "$EXP_ART/AU/Prismatic Forge Exp.component" "$EXP_AU" "Prismatic Forge Exp"
        echo "ok (Vfg1 in $ART; VfgX installed as built)"
        production_diff
    else
        same_binary "$ART/VST3/Prismatic Forge.vst3" "$VST3" "Prismatic Forge"
        same_binary "$ART/AU/Prismatic Forge.component" "$AU" "Prismatic Forge"
        echo "ok (Vfg1 installed as built)"
    fi
fi

step "unit tests"
if ! "./$BUILD/VibeForgeTests_artefacts/Release/VibeForgeTests" > "$LOGS/tests.log" 2>&1; then
    echo "FAILED"; grep -B3 "!!!" "$LOGS/tests.log" | head -30; tail -1 "$LOGS/tests.log"; exit 1
fi
echo "ok ($(tail -1 "$LOGS/tests.log"))"

if [[ "$MODE" == "--exp" ]]; then
    sets_check
    if [[ $EXP_TREE == 1 ]]; then
        validate "pluginval 10 (Vfg1 VST3)" "$ART/VST3/Prismatic Forge.vst3" pluginval-vfg1-vst3
        skip "pluginval 10 (Vfg1 AU)" "an AU host would load the installed Vfg1 (main's), not this build; $NOT_YET"
        validate "pluginval 10 (VfgX VST3)" "$EXP_VST3" pluginval-vfgx-vst3
        validate "pluginval 10 (VfgX AU)" "$EXP_AU" pluginval-vfgx-au
        skip "auval (Vfg1)" "auval finds Vfg1 installed, and the slot keeps main's; $NOT_YET"
        auval_step "auval (VfgX)" VfgX auval-vfgx
        skip "null test (Vfg1)" "its AU half would be main's installed Vfg1; $NOT_YET"
        null_step "null test VST3 vs AU (VfgX)" "$EXP_VST3" "$EXP_AU" null-vfgx
        trap - EXIT
        slot_check || exit 1
    else
        validate "pluginval 10 (Vfg1 VST3)" "$VST3" pluginval-vst3
        validate "pluginval 10 (Vfg1 AU)" "$AU" pluginval-au
        auval_step "auval (Vfg1)" Vfg1 auval
        null_step "null test VST3 vs AU (Vfg1)" "$VST3" "$AU" null
        skip "VfgX" "this branch has no Exp target"
    fi
    echo "all checks passed in $((SECONDS - START)) s"
    exit 0
fi

step "pluginval 10 (VST3)"
"$PV" --strictness-level 10 --validate-in-process "$VST3" > "$LOGS/pluginval-vst3.log" 2>&1 || { echo "FAILED"; keep "$LOGS/pluginval-vst3.log"; tail -20 "$LOGS/pluginval-vst3.log"; exit 1; }
ok

if [[ "${1:-}" == "--full" ]]; then
    step "pluginval 10 (AU)"
    "$PV" --strictness-level 10 --validate-in-process "$AU" > "$LOGS/pluginval-au.log" 2>&1 || { echo "FAILED"; keep "$LOGS/pluginval-au.log"; tail -20 "$LOGS/pluginval-au.log"; exit 1; }
    ok
    step "auval"
    auval -v aumu Vfg1 Vbfg > "$LOGS/auval.log" 2>&1 || { echo "FAILED"; keep "$LOGS/auval.log"; tail -20 "$LOGS/auval.log"; exit 1; }
    ok
    step "null test VST3 vs AU"
    "./$BUILD/VibeForgeNullTest_artefacts/Release/VibeForgeNullTest" > "$LOGS/null.log" 2>&1 || { echo "FAILED"; cat "$LOGS/null.log"; exit 1; }
    ok
fi
echo "all checks passed"

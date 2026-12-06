#!/usr/bin/env bash
# Serializa o build.bat entre sessões/agentes paralelos (mkdir = mutex atômico).
# Uso: bash tools/build_locked.sh <rotulo> [ship|minidump|dev|autotest]   → log em %TEMP%/amphs_build_<rotulo>.log
label="${1:-build}"
mode="${2:-ship}"
root="C:/Users/mahir/source/repos/ImGuiMenu-s"
lock="$root/.build.lock"
log="$(cygpath -u "$TEMP" 2>/dev/null || echo /tmp)/amphs_build_${label}.log"
waited=0
until mkdir "$lock" 2>/dev/null; do
  # lock velho (>20 min) = dono morreu
  if [ -n "$(find "$lock" -maxdepth 0 -mmin +20 2>/dev/null)" ]; then rmdir "$lock" 2>/dev/null; continue; fi
  [ $waited -eq 0 ] && echo "aguardando outro build terminar..."
  waited=1; sleep 5
done
echo "$label $$" > "$lock/owner"
trap 'rm -rf "$lock"' EXIT
cmd.exe //c "C:\\Users\\mahir\\source\\repos\\ImGuiMenu-s\\build.bat $mode" > "$log" 2>&1
rc=$?
echo "exit=$rc  log=$log"
grep -E "error|FAILED|Done:" "$log" | head -40
exit $rc

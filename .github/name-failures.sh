#!/usr/bin/env bash
# The failed tests of a run, as annotations of it: the check's page names each and says what it expected, and whoever reads the run needs
# neither the log nor a login. Ten a step is as many as GitHub shows. A test that began and never ended - the program fell in it - is one.
#
# Usage:  bash .github/name-failures.sh <log>...        a test program's output, or ctest's (Testing/Temporary/LastTest.log)
set -u

for log in "$@"; do
  [ -f "$log" ] || continue
  tr -d '\r' < "$log" | awk '
    function tell(name, said) { if (!(name in told) && ++count <= 10) { told[name] = 1; print "::error title=" name "::" said } }
    function begin(name)      { if (running != "") tell(running, "did not end%0A" said); running = name; said = ""; lines = 0 }
    /^\[ RUN      \] / { begin(substr($0, 14)); next }
    /^\[       OK \] |^\[  SKIPPED \] / { running = ""; next }
    /^\[  FAILED  \] .* \([0-9]+ ms\)$/ { tell(running, said == "" ? "failed" : said); running = ""; next }
    running != "" && lines < 12 { line = substr($0, 1, 300); gsub(/%/, "%25", line); said = said (lines++ ? "%0A" : "") line }
    END { begin("") }
  '
done

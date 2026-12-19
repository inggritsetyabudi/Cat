#!/bin/sh
echo "::error::compile $*"
"$@"
rc=$?
if [ $rc -ne 0 ]; then echo "::error::compile FAILED rc=$rc $*"; fi
exit $rc

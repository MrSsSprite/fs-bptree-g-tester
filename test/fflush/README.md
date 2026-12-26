# Flush to File Test
This unit tests whether the code flushes cached content to file correctly.

The unload check reads header counts, node metadata, keys, values and
child indices from the file before reloading. After building, run
`python3 test/adversaries/check.py fflush` to corrupt one field per
disposable run and check the exact failure. Separate child processes
limit writes with POSIX `RLIMIT_FSIZE` to exercise real node, dirty-tree
and empty-header write errors in both layouts. They exit without retrying
a failed unload. A failed explicit flush must leave the node dirty in
this regression test. The probe makes no crash-recovery assertion.

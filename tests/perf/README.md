# Reproducible performance measurements

The optional dependency-order benchmark exercises the actual `tools/buildall`
ordering function against generated acyclic graphs:

```sh
python3 -B tests/perf/bench_build_order.py
```

It uses only Python's standard library and needs no build cache, root,
network, package installation, or hardware profiling tools. Each workload
is warmed up once and timed five times. Smaller (128), medium (512), and
larger (1024) graphs include both long dependency chains and eight-wide
layers. These deliberately stress graph ordering, not recipe parsing, disk
I/O, package compilation or the desktop.

JSON output lists each sample and the median wall-clock and process-CPU
time in nanoseconds, along with node and edge counts. Every sample must
preserve its original dependency edges and place dependencies before their
dependents. To reduce work on slower hardware, use `--size 128 --samples 3`.

For before/after comparisons run the same script (schema, graph sizes, and
sample count), Python version, and machine on both commits; repeat if the
samples fluctuate. Record the command and commit with the results. CPU
time can help distinguish computation from scheduling delays, but wall
time still matters for a person waiting on the planner. Neither is a
measurement of physical desktop responsiveness or boot speed.

There is no timing pass/fail limit: CI tests correctness, not the speed
of whichever shared runner was assigned.

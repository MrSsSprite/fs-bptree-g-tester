# Shared test helpers

The runnable units under `test/` share these helpers.

| Module | Purpose |
| --- | --- |
| `progress.{c,h}` | Live terminal progress, log verdicts and line termination. |
| `test_bptr_setup.{c,h}` | Fixture paths and Unity-asserting tree creation. |
| `test_bptr_temp.{c,h}` | Tree parameter matrices used by cache and flush tests. |
| `node_layout.h` | Independent capacity, occupancy and alignment checks. |
| `test_util.h` | Umbrella header for the progress, setup and template helpers. |

Include a specific header, such as `progress.h`, or include `test_util.h`.
`config.mk` adds this directory to the include path and compiles its C sources
into `obj/test_util/`, which is linked through `PREREQ_OBJS`. Standalone checks
can link an individual helper object when they do not need the core or the
other helpers.

Include `node_layout.h` directly for metadata checks. Capacities and minimum
occupancies follow the [image format](../../utils/temp/FORMAT.md). The
tests allow padding between the keys and values. As a regression check
they expect leaf value offsets aligned for `max_align_t` and branch offsets
aligned for their index width. The exact leaf alignment is a test assumption.

There is no runnable unit or Makefile here. Root `make` discovers test units
through `test/*/Makefile`, so it skips this directory.

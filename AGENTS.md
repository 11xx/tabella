# tabella

Public-domain C11 library that writes lossless WebP and reads lossless and lossy WebP, with no dependencies beyond libc and threads.

## Rules that are easy to miss

- `make -j8 check-landing` is the gate of a landing: every test program, the longest ones with fewer cases, under the address and undefined sanitizers. Keep it under 30 seconds. `make -j8 check` is the gate of a publication and runs everything. Both need libwebp and a C++ compiler, the library does not.
- `make check-tool` checks the command line tool (`PAGELLA=../pagella` unless pagella is installed), `make check-install` the installation. The library must not need `tools/`.
- A file must not depend on the number of threads, the processor or the compiler.
- Copy no code from other codecs. Rivals are fetched for benchmarks and never stored here.
- The writer is tuned on titellus's tuning pictures only (`score.py`). Its `check` pictures are for measuring, its `held` ones for releases.
- Test pictures are drawn or come from public, freely licensed sources. Never capture a real person's screen, and keep user paths out of tests and logs.

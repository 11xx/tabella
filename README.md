# tabella

A fast lossless WebP library for photographs, drawings, logos and icons.

To choose how to compress a photograph, tabella tries a few ways on small samples, taking in both the clear sky and the leaves on a tree. Every pixel comes back exactly, even the colour of a fully transparent one.

## Smaller than libwebp at level 6, in an eighth of the time

<p align="center"><picture>
  <source media="(max-width: 600px) and (prefers-color-scheme: dark)" srcset="docs/images/speed-narrow-dark.svg">
  <source media="(max-width: 600px)" srcset="docs/images/speed-narrow-light.svg">
  <source media="(prefers-color-scheme: dark)" srcset="docs/images/speed-dark.svg">
  <img src="docs/images/speed-light.svg" width="840" alt="Average lossless WebP size and time to save and open. tabella takes 32 ms on eight threads or 46 ms on one for 172 kB. libwebp takes 86 ms for 593 kB at its fastest, 273 ms for 179 kB at level 6 and 4.8 seconds for 170 kB at level 9.">
</picture></p>

On eight threads, tabella saved a picture and opened it again in 32 ms. Even on one, it took about half the time libwebp needed at its fastest setting. Only levels 8 and 9 of libwebp made smaller files, by less than 1%.

These are geometric means over 25 screens, documents, maps, diagrams and photographs, each saved and opened in a fresh process on a four-core Intel i7-6700.

## Pictures for the web

We tried 52 pictures from the web on one thread. Saving a picture took 5.4 ms with tabella and 25.6 ms with libwebp at level 6. Opening it took 0.65 ms with tabella and 1.1 ms with libwebp. tabella's files were 1% smaller.

The four large photographs took an average of 53 ms each to save with tabella and 345 ms with libwebp. tabella's files were 3% smaller. If you can spare a little detail, lossy WebP makes much smaller photographs.

## Install

The library needs only a C11 compiler and GNU Make.

```sh
make && make install
```

`PREFIX` defaults to `~/.local`. On Linux, `make install-shared` adds the shared library.

The command line tool converts PNG to WebP and back using [pagella](https://github.com/11xx/pagella), our PNG library.

```sh
git clone https://github.com/11xx/pagella ../pagella
make -C ../pagella
make tool install-tool PAGELLA=../pagella
```

Run `tabella logo.png` to get `logo.webp`, or `tabella photo.webp` to get `photo.png`. Animations stay animations, and colour profiles, Exif and XMP go both ways.

[The header](include/tabella.h) explains the library. [How it works](docs/how-it-works.md).

## Before you rely on it

This is a research preview. tabella opens both lossy and lossless WebP files. It saves only lossless WebP, up to 16,383 pixels on each side.

The tests compare pixels with libwebp. They run on x86-64, 32-bit x86, 64-bit ARM and macOS.

## Licence

Public domain, under the [Unlicense](UNLICENSE).

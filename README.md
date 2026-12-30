# tabella

Writes lossless WebP about eight times faster than libwebp, at nearly the same size.

WebP is really two formats. The lossy one replaces JPEG, and the lossless one replaces PNG. This library is for the lossless one: logos, drawings, screenshots, and photos that have to stay exact.

It opens in every browser and makes small files, but libwebp needs a while to write them. Its fastest level is quicker and gives up most of what makes the format worth it. This library doesn't make you choose:

| 25 screens, documents, maps and photos | Size | Save | Open |
|---|---:|---:|---:|
| tabella, 8 threads | 184 kB | 11.9 ms | 6.3 ms |
| tabella, 1 thread | 184 kB | 21.6 ms | 6.2 ms |
| libwebp, level 6 | 179 kB | 163.9 ms | 6.5 ms |
| libwebp, level 0 | 593 kB | 37.4 ms | 15.3 ms |

You get a normal `.webp` file, and every pixel comes back exactly. These are averages, each call in a new process. Photos open 1.5 times faster than with libwebp, and pages of code a little slower. Photos and maps come out 8 to 12% larger than at level 6.

If the programs you use can open JPEG XL, use [titellus](https://github.com/11xx/titellus) instead. Its files are a quarter smaller, and it is more than twice as fast. For PNG there is [pagella](https://github.com/11xx/pagella).

## Install

```sh
make && make install
```

Everything goes into `~/.local`. Set `PREFIX` to install somewhere else.

You need a C11 compiler and GNU Make. [The header](include/tabella.h) explains the library, and `pkg-config --static --cflags --libs tabella` says how to link it:

```c
tabella_picture picture = {pixels, stride, width, height, TABELLA_BGRX};
uint8_t *file;
size_t size;
tabella_write(&picture, NULL, &file, &size);
```

## Before you rely on it

This is a research preview.

- It is lossless only, and won't open lossy or animated WebP files. If a photo may lose a little, lossy WebP from libwebp is many times smaller.
- No side can be longer than 16,383 pixels. That is a limit of WebP.
- It doesn't write colour profiles yet. When it opens a file, it says whether there is one.
- Its files are checked pixel by pixel with libwebp and FFmpeg. The reader has been given broken files and fuzzed, but nobody else has reviewed it.
- It is fastest on x86 processors with AVX2. Elsewhere it is plain C, which writes the same files but has only been tested on x86.

[How it works](docs/how-it-works.md).

## The name

In Latin, a tabella is a small tablet. It was also a small painting, and a letter to be carried to someone.

## Licence

Public domain, under the [Unlicense](UNLICENSE).

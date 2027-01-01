# How it works

## Writing

libwebp tries many ways to code a picture and looks at every pixel in each. This writer tries a few ways on a small part of the picture, and mostly looks at places where something changes.

1. **Edges.** One bit for each pixel says whether it equals the one to the left, another whether it equals the one above. On a screen, most do. Later steps jump from edge to edge by counting bits. (`marks.c`)
2. **A sample.** A picture of more than 65,536 pixels is judged by eight parts of 16 rows. They are taken from the quietest to the noisiest places in even steps, so that a photograph in a page of text has its share. (`view.c`)
3. **Ways.** Pixels can stay as they are, give up what red and blue share with green, become places in a palette, several of which may stand in one pixel, or be guessed from their neighbours. The sample is searched for copies in each way that is worth looking at, and the way with the fewest bits is taken. In a picture without a sample, 32,768 pixels in the middle are enough. Where nearly half of the picture is clearly better guessed, nothing else is tried. The search also tells which size of the colour cache is best, and what each symbol costs. A cache that hardly saves anything is left out, since readers put copied pixels into it as well. A palette goes from each colour to the nearest one that is left, so that it takes few bits itself. (`body_out.c`, `palette.c`, `prices.c`)
4. **Guesses.** Regions of 32 by 32 pixels in which few pixels equal a neighbour are guessed as in PNG, in one of 13 ways for each tile of 4 to 32 pixels. The rest stay as they are, so that text still repeats exactly. What green says about red and blue in a tile, and red about blue, is taken off as well. (`guess.c`, `cross.c`)
5. **Copies.** Each place where a copy could begin or end is a node, and the cheapest way from the first pixel to the last one is written. So a copy is only taken when it costs less than the pixels or the cached colours that it stands for. Copies are looked for where an edge begins, among the last places with the same pixels. While another copy goes on there, only long ones are. (`find.c`)
6. **Codes.** Tiles are sorted into at most 24 groups by a few counts, fewer in a small picture, and groups are joined while that saves bits. Then each tile moves to the group in which its symbols cost least. Each group has its own codes, whose lengths are chosen so that they and the text written with them are small together. (`groups.c`, `codes_out.c`)

Copies are searched in strips of 128 Ki pixels, or a 64th of a larger picture, each of which may look back into the ones before. The strips are the same for any number of threads, and so is the file. Each thread takes some strips that follow each other, and first finds out what all before them left behind. (`stream_out.c`)

In a new process, the system has to find memory for each page that is touched for the first time, which takes about as long as reading 10 kB. So the writer takes few large blocks, which lie so that they can have large pages, and uses them again: the prices of tiles stand where their traits were, and the bits of a strip where its tokens were. (`fresh.c`)

## Animations

A frame of a WebP animation is a picture of its own that covers a rectangle of the canvas. It cannot copy from the frame before, so all that can be saved is what a frame need not say. (`animation_out.c`, `changes.c`)

- The rectangle holds all pixels that differ from the picture before, and begins at even places, as the format wants.
- Inside of it, pixels that do not change become transparent, so that the old ones show through. When that takes away too few of the edges on which the size depends, the frame says all pixels instead. It also does where a transparent pixel has a colour of its own: RFC 9649 turns it black when another is laid over it, while libwebp keeps it.
- Where new pixels are not opaque they cannot be laid over old ones. Then the rectangle takes the place of what is there, or the place of the last frame is cleared first: whichever leaves fewer edges.
- A picture like the one before only lets that one last longer.
- After ten seconds the next change is a full picture, so that a player can go on from there.

## Reading

`container.c` finds the parts of a file, and no other part of the library looks at chunks. `player.c` lays the frames of an animation over each other on a canvas of its own and copies what changed to the caller. It shows what libwebp shows, also where RFC 9649 says something else, as `tabella.h` lists.

### Lossless pictures

The bits have to be read in order, so one thread does it. (`pixels_in.c`)

- When each pixel can be restored by itself, it is stored for good at once, in the order of colours that the caller wants. Copies are made among finished pixels. (`rows_in.c`)
- Each group of tiles has its own codes, and a row of tiles visits many groups. The tables of a group look at 7 to 9 bits and take 4 KB in all, so that they stay in the nearest cache. Longer codes go on in another table. (`codes_in.c`)
- Pixels that were copied go into the colour cache eight at a time. To put the newest ones there twice changes nothing, so an uneven rest is done together with the pixels before it.
- Pictures with guesses are read some rows at a time and restored while these are still in the cache of the processor. Of the coded pixels only those are kept that a copy can still reach, 8 MB at most. (`rows_in.c`, `restore.c`)
- A guess often needs the pixel to the left, and a mean rounds down where processors round up. With all colours turned into their complements the processor's way is the right one, in one step.
- Vector code is written once. For ARM, `vectors.h` says what the operations of x86 processors mean there, and a register of 256 bits is two of 128. ARM with the highest byte first, all other processors, and what gcc builds for Windows, run plain C. (`cpu.h`, `vectors.h`)

A second thread helps in two ways. It restores rows while the first one reads those that follow. Where nothing has to be restored, it asks the system for the memory of pixels that are yet to come, which in a new process takes longer than to read them. (`fresh.c`)

### Lossy pictures

A lossy picture is a VP8 key frame: blocks of 16 by 16 pixels, each guessed from its neighbours and corrected by coefficients, then smoothed along the edges. RFC 6386 says to the bit what comes out. How chroma is spread over the pixels and turned into colours is left open there, and done so that all pixels are those of libwebp.

1. **Modes and tokens.** The first stream of bits says how each block is guessed, one to eight others hold the coefficients. Every step waits for the one before, so this takes most of the time, and the way from step to step is kept short. (`lossy_bits.h`, `lossy_head.c`, `lossy_tokens.c`)
2. **Blocks.** Each one is put together in a small square of memory, with the pixels around it as they were before smoothing. For small blocks, all means of two or three neighbours are made at once, and a table picks from them for each mode. (`lossy_predict.c`)
3. **Edges.** A finished block goes into its row, and its edges are smoothed at once. Luma and chroma go through one vector side by side. (`lossy_edges.c`)
4. **Colours.** The lines that nothing changes any more go straight into the memory of the caller. (`lossy_colours.c`)
5. **Alpha** has a chunk of its own, either plain or as the green of a lossless picture. It is read only for layouts that have it. (`lossy_alpha.c`)

One thread holds two rows of blocks at a time, several hold two more than there are threads. Each takes the next row, reads its tokens as soon as those before them in the same stream are read, and then rebuilds blocks two behind the row above. Most writers make one stream of tokens, which leaves work for two or three threads. (`lossy_read.c`)

## Checks

`make -j8 check` builds the library four ways: plainly, with the address and undefined behaviour sanitizers, without vector code, and with the thread sanitizer. Each build

- writes random pictures, reads them with libwebp and by itself, and reads what libwebp writes of them, in all layouts;
- lays out files from random chunks and finds the same parts as libwebp's demuxer;
- reads lossy files of libwebp's writer with random settings, and random streams that use all that the format has, with one thread and with several, and compares with what libwebp reads;
- plays random animations that libwebp joined from lossless and lossy frames, and has libwebp play those that it wrote, with the same pixels each time;
- writes with one thread and with several, and compares the files;
- reads files that were broken in many ways, with nothing behind the memory that it may touch;
- lets each request for memory fail in turn.

`make -j8 check-landing` takes less than half a minute and is for every change: all test programs, the longest ones with fewer cases, in the build with the address and undefined behaviour sanitizers. What only the whole check finds are faults of the other three builds, such as in the code without vectors, differences between builds, races between threads, and rare cases.

All builds have to write the same bytes. `make fuzz` lets libFuzzer look for more, and `tests/second.sh` compares with FFmpeg's own decoder.

The checks on GitHub run all this with gcc and clang on x86-64 and ARM, and the tests without sanitizers on 32-bit x86 and macOS. The sums that the random test prints have to be the same on all of them. Once a day the fuzzer goes on from what it found before.

`make CC=aarch64-linux-gnu-gcc RUNNER=qemu-aarch64 test` runs the tests for another processor under an emulator. They also pass on s390x, where the highest byte of a number comes first, on ARMv7, with musl, and on Windows with MinGW.

## The tool

`tabella picture.png` (`tools/`) is a program of its own that uses the library like any other, and pagella for PNG.

- A WebP file without a profile is sRGB. PNG files that say that they have other colours are refused, unless they say so with a profile, which goes along in both directions, or `-s` takes them for sRGB.
- Lossy WebP files become PNG files with the pixels that they show.
- Exif and XMP go along in both directions. All else is dropped and named.
- Animations are played by one library and written by the other, with the same times in whole milliseconds. One is refused if frames of at most 10 milliseconds would be joined with others, because browsers show such frames for longer.
- The new file is played beside the old one and compared. It is written beside its place, read back from there, and renamed.

`make check-tool` gives it files of both formats, damaged ones, odd names and folders that it may not write to, and compares with libwebp where that is installed.

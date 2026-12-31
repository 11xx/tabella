# How it works

## Writing

libwebp tries many ways to code a picture and looks at every pixel in each. This writer decides once, and mostly looks at places where something changes.

1. **Edges.** One bit for each pixel says whether it equals the one to the left, another whether it equals the one above. On a screen, most do. Later steps jump from edge to edge by counting bits. (`marks.c`)
2. **Colours.** A picture of up to 256 colours is written by index. The table never has fewer than 17 entries, since readers would have to take pixels apart otherwise. (`write.c`)
3. **Guesses.** In other pictures, tiles of 32 by 32 pixels in which few pixels equal a neighbour are guessed from their neighbours, as in PNG. The rest stay as they are, so that text still repeats exactly. When fewer than 3% of the tiles want it, none are guessed, because it makes readers go over all pixels twice. (`guess.c`)
4. **Copies.** They are looked for only where an edge begins, among the last places with the same pixels. A copy grows in both directions and may swallow whole steps before it. (`find.c`)
5. **Codes.** Tiles are sorted into at most 24 groups by a few counts, and groups are joined while that saves bits. Each group has its own codes. (`groups.c`, `codes_out.c`)

Copies are searched in strips of 256 Ki pixels, each of which may look back into the ones before. The strips are the same for any number of threads, and so is the file.

## Animations

A frame of a WebP animation is a picture of its own that covers a rectangle of the canvas. It cannot copy from the frame before, so all that can be saved is what a frame need not say. (`animation_out.c`, `changes.c`)

- The rectangle holds all pixels that differ from the picture before, and begins at even places, as the format wants.
- Inside of it, pixels that do not change may be transparent, so that the old ones show through. A pixel becomes transparent when it continues its neighbours that way or begins a run of such pixels, and stays as it is when that costs nothing.
- Where new pixels are not opaque they cannot be laid over old ones. Then the rectangle takes the place of what is there, or the place of the last frame is cleared first: whichever leaves fewer edges.
- A picture like the one before only lets that one last longer.
- After ten seconds the next change is a full picture, so that a player can go on from there.

## Reading

The bits of a WebP file have to be read in order, so one thread does it.

- When each pixel can be restored by itself, it is stored for good at once, in the order of colours that the caller wants. Copies are made among finished pixels.
- Red and blue are looked up together, with 11 bits. Most pixels take two steps through the tables in place of three.
- Pictures with guesses are read 16 rows at a time and restored while these are still in the cache of the processor.

`container.c` finds the parts of a file, and no other part of the library looks at chunks. `player.c` lays the frames of an animation over each other on a canvas of its own and copies what changed to the caller. Where the format does not say how to round, it does as libwebp.

## Checks

`make -j8 check` builds the library four ways: plainly, with the address and undefined behaviour sanitizers, without vector code, and with the thread sanitizer. Each build

- writes random pictures, reads them with libwebp and by itself, and reads what libwebp writes of them, in all layouts;
- lays out files from random chunks and finds the same parts as libwebp's demuxer;
- plays random animations that libwebp joined, and has libwebp play those that it wrote, with the same pixels each time;
- writes with one thread and with several, and compares the files;
- reads files that were broken in many ways, with nothing behind the memory that it may touch;
- lets each request for memory fail in turn.

All builds have to write the same bytes. `make fuzz` lets libFuzzer look for more, and `tests/second.sh` compares with FFmpeg's own decoder.

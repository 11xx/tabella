# webp-trial

A trial: can lossless WebP be written much faster at nearly the size of libwebp's level 6? It writes 8-bit RGB and RGBA on one thread and needs AVX2. It is not a library yet: memory that runs out is not handled, and there is no reader.

    make try && ./try -n 5 picture.tpic     write, read back with libwebp, compare
    make random && ./random 0 1000          the same with random pictures, under sanitizers
    make race && ./race 5 pictures          turns with libwebp and titellus
    ./score.py                              all tuning pictures of titellus, compared with kept results

How it works:

- Bits mark the pixels that equal the one to the left or the one above. Everything after that visits only places where something changes.
- Copies are looked for where an edge begins, among the last four places with the same four pixels (two in pictures of many colours). A copy grows in both directions and may swallow whole steps before it.
- Pictures of up to 256 colours are written by index. The table never has fewer than 17 entries, since readers would pack pixels otherwise.
- In other pictures, tiles of 32 by 32 in which few pixels equal a neighbour are guessed from their neighbours. The rest stay as they are.
- Tiles are sorted into at most 24 groups by a few counts, and groups are joined while that saves bits. Each has its own codes.

# Changelog

The version follows the [PVP](https://pvp.haskell.org/): in `0.1.0` the first two numbers together are the major version.

## Unreleased

- Writes 8-bit pictures, with or without alpha and with red or blue first, as lossless WebP with one default setting, on many threads. The file does not depend on how many.
- Writes animations: `tabella_animation_writer` takes full pictures and finds out what changed. All players that follow RFC 9649 show the same pixels, including the colours of transparent ones.
- Keeps ICC profile, EXIF and XMP to the byte: `extras` in the options for writing, and `tabella_read_extras`.
- Reads all WebP files, lossless and lossy ones, within a memory limit, and large pictures with more than one thread. The pixels of lossy files are those of libwebp. `tabella_player` plays animations and gives one full picture after another, `tabella_read` gives the first, and `tabella_read_info` says how many there are. Files that are broken or cut off give a status that says so, as do animations with a frame that holds no picture or two, or has another size than it says. Notes and unknown chunks are found anywhere in a file, also before its header.
- Says how long sides can be: `TABELLA_MOST_SIDE_WRITTEN` is 16,383, and `TABELLA_MOST_SIDE_READ` is 16,384, which lossless files of other programs can have. A file that needs more memory than the usual limit is `TABELLA_TOO_LARGE`, also for `tabella_player` and `tabella_read_extras`.
- Reads and writes with vector code on 64-bit ARM as well as on x86 processors with AVX2. What gcc builds for Windows does without it.
- `make tool` builds `tabella`, which turns PNG into WebP and all WebP files into PNG from the command line. It keeps animations, Exif, XMP and colour profiles in both directions, and refuses to lose colours unasked.
- `make shared` and `make install-shared` give a shared library with only the public names.
- Writes the same files on x86-64, 32-bit x86, ARM, machines with the highest byte first, and Windows.

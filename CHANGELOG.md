# Changelog

The version follows the [PVP](https://pvp.haskell.org/): in `0.1.0` the first two numbers together are the major version.

## Unreleased

- Writes 8-bit pictures, with or without alpha and with red or blue first, as lossless WebP with one default setting, on many threads. The file does not depend on how many.
- Writes animations: `tabella_animation_writer` takes full pictures and finds out what changed.
- Keeps ICC profile, EXIF and XMP to the byte: `extras` in the options for writing, and `tabella_read_extras`.
- Reads all lossless WebP files within a memory limit, large pictures with a second thread. `tabella_player` plays animations and gives one full picture after another, `tabella_read` gives the first, and `tabella_read_info` says how many there are. Files that are broken, cut off or not supported give a status that says so.

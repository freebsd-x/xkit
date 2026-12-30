# Tools for xkit's media layer

`include/xkit/media/` is FreeBSD-X's own code (MIT). Two things in it are made by the tools
here rather than written by hand.

## The MP3 decoder's tables (`mp3_tables.h`)

The fixed tables of ISO/IEC 11172-3 and 13818-3 (Huffman codes, band widths, the synthesis
window). The numbers are the standard's; they were taken from minimp3
(https://github.com/lieff/minimp3, CC0, the file `minimp3.h`), which holds them packed for
its own lookups. Nothing of ffmpeg, mpg123 or lame (LGPL) was used.

To make the header again, with `minimp3.h` put beside these files (it isn't kept here):

    c++ -std=c++20 -O1 -w -o fit_window fit_window.cc && ./fit_window > window.inc
    python3 gen_tables.py minimp3.h window.inc ../../include/xkit/media/mp3_tables.h

`gen_tables.py` walks every Huffman code out of the packed tables into the plain list the
standard prints, and checks each table is complete. `fit_window.cc` recovers the 512-number
synthesis window: our filterbank, written as the standard's flow chart has it, runs beside
minimp3's on random input, and the window is solved for; every number lands on a whole
1/65536, as the standard's table has them.

## The test files (`tests/data/media/`)

`make_test_files.sh <folder>` makes them again (it needs `ffmpeg`, `lame` and `python3`, and
`make_flac.py` from here), with what the tests expect of them
(`tests/unit/media/files_expected.inc`). The sounds are made by the script itself; the MP3
files' expected samples are ffmpeg's decoding of them, kept as FLAC.
